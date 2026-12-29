#include "fast/extension/nri_pica_scanout_pass.h"

#ifdef ENABLE_OOT3D_VULKAN

#include "fast/extension/nri_interop_context.h"
#include "fast/vr/vr_pass_map.h"

#ifdef ENABLE_OOT3D_NRI
#include "nri_interop_internal.h"
#include <Extensions/NRIHelper.h>
#include <NRI.h>
#endif


#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace Fast::Extension {
namespace {
constexpr uint32_t kFrameSlots = 2U;
constexpr uint32_t kDrawsPerFrame = 8U;

std::vector<uint32_t> Compile(Renderer::CachedPassShaderCompiler& shaders, const std::string& source,
                              Renderer::SpirvStage kind,
                              const char* name) {
    return shaders.Resolve(source, kind, name);
}
} // namespace

struct NriPicaScanoutPass::Impl {
    VkDevice Device = VK_NULL_HANDLE;
    NriInteropContext* Interop = nullptr;
    VkFormat TargetFormat = VK_FORMAT_UNDEFINED;
    ResourceStateTracker TargetStates;
    EffectPassBarrierExecution LastBarrierExecution;
    std::string Reason = "NRI PICA scanout is not initialized";
    bool DiagnosticSolid = false;
    // The lean scan-out (no scene effects' code) for draws that compose none (TRIAEVUM_SCANOUT_LEAN=0: never)
    bool LeanAllowed = true;
#ifdef ENABLE_OOT3D_NRI
    nri::CoreInterface* Core = nullptr;
    nri::PipelineLayout* PipelineLayout = nullptr;
    nri::Pipeline* BasePipeline = nullptr;
    nri::Pipeline* OverlayPipeline = nullptr;
    nri::Pipeline* LeanBasePipeline = nullptr;
    nri::Pipeline* LeanOverlayPipeline = nullptr;
    nri::Descriptor* Sampler = nullptr;
    // The offscreen role keeps its own pipeline so a boundary materialization
    // never disturbs the swapchain-target scanout state.
    VkFormat OffscreenFormat = VK_FORMAT_UNDEFINED;
    nri::Pipeline* OffscreenPipeline = nullptr;
    nri::Pipeline* LeanOffscreenPipeline = nullptr;

    // Creates (or reuses) the pipelines of one declared target role. `overlay`
    // is the presentation-only overlay pipeline slot; the offscreen role passes
    // null because it never blends over an existing image. Returns false and
    // keeps `Reason` set when this device cannot express the role.
    bool ConfigureTarget(VkFormat format, PicaScanoutOrientation orientation,
                         VkFormat& formatSlot, nri::Pipeline*& base,
                         nri::Pipeline** overlay, nri::Pipeline*& leanBase,
                         nri::Pipeline** leanOverlay);
    struct FrameDescriptors {
        nri::DescriptorPool* Pool = nullptr;
        std::array<nri::DescriptorSet*, kDrawsPerFrame> Sets{};
        uint64_t FrameId = std::numeric_limits<uint64_t>::max();
        uint32_t Used = 0;
    };
    std::array<FrameDescriptors, kFrameSlots> Frames{};
#endif
};

NriPicaScanoutPass::NriPicaScanoutPass()
    : mImpl(std::make_unique<Impl>()) {}
NriPicaScanoutPass::~NriPicaScanoutPass() { Shutdown(); }

bool NriPicaScanoutPass::Initialize(
    VkDevice device, NriInteropContext& interop) {
    Shutdown();
    mImpl->Device = device;
    mImpl->Interop = &interop;
    if (const char* solid = std::getenv("TRIAEVUM_VULKAN_SCANOUT_SOLID");
        solid && std::string_view(solid) == "1") {
        mImpl->DiagnosticSolid = true;
        std::fprintf(stderr, "TRIAEVUM_VULKAN_SCANOUT_SOLID enabled=1 color=green\n");
    }
    if (const char* lean = std::getenv("TRIAEVUM_SCANOUT_LEAN"); lean && std::string_view(lean) == "0") {
        mImpl->LeanAllowed = false;
        std::fprintf(stderr, "TRIAEVUM_SCANOUT_LEAN=0: the full scan-out shader always\n");
    }
    if (const char* enabled = std::getenv("OOT3D_GRAPHICS_NRI_SCANOUT");
        enabled != nullptr && std::string_view(enabled) == "0") {
        mImpl->Reason = "NRI PICA scanout disabled by environment";
        return false;
    }
    if (!interop.Available()) {
        mImpl->Reason = interop.UnavailableReason();
        return false;
    }
    if (!interop.DynamicRenderingAvailable()) {
        mImpl->Reason =
            "NRI PICA scanout requires VK_KHR_dynamic_rendering";
        return false;
    }
    if (device == VK_NULL_HANDLE) {
        mImpl->Reason = "NRI PICA scanout device is invalid";
        return false;
    }
#ifndef ENABLE_OOT3D_NRI
    mImpl->Reason = "NRI PICA scanout support was not compiled";
    return false;
#else
    try {
        nri::Device* nriDevice = NriInteropAccess::Device(interop);
        mImpl->Core = NriInteropAccess::Core(interop);
        if (nriDevice == nullptr || mImpl->Core == nullptr)
            throw std::runtime_error("NRI scanout device unavailable");

        std::array<nri::DescriptorRangeDesc, 12> ranges{};
        for (uint32_t binding = 0; binding < 11U; ++binding) {
            ranges[binding] = {
                binding, 1, nri::DescriptorType::TEXTURE,
                nri::StageBits::FRAGMENT_SHADER};
        }
        ranges[11] = { 11, 1, nri::DescriptorType::SAMPLER, nri::StageBits::FRAGMENT_SHADER };
        nri::DescriptorSetDesc setDesc{};
        setDesc.ranges = ranges.data();
        setDesc.rangeNum = static_cast<uint32_t>(ranges.size());
        nri::RootConstantDesc root{};
        root.size = sizeof(PicaScanoutPushConstants);
        root.shaderStages = nri::StageBits::FRAGMENT_SHADER;
        nri::PipelineLayoutDesc layout{};
        layout.rootConstants = &root;
        layout.rootConstantNum = 1;
        layout.descriptorSets = &setDesc;
        layout.descriptorSetNum = 1;
        layout.shaderStages =
            nri::StageBits::VERTEX_SHADER |
            nri::StageBits::FRAGMENT_SHADER;
        layout.flags =
            nri::PipelineLayoutBits::IGNORE_GLOBAL_SPIRV_OFFSETS;
        if (mImpl->Core->CreatePipelineLayout(
                *nriDevice, layout, mImpl->PipelineLayout) !=
            nri::Result::SUCCESS)
            throw std::runtime_error("NRI scanout layout creation failed");

        nri::SamplerDesc sampler{};
        sampler.filters = {nri::Filter::LINEAR, nri::Filter::LINEAR,
                           nri::Filter::NEAREST};
        sampler.addressModes = {nri::AddressMode::CLAMP_TO_EDGE,
                                nri::AddressMode::CLAMP_TO_EDGE,
                                nri::AddressMode::CLAMP_TO_EDGE};
        if (mImpl->Core->CreateSampler(
                *nriDevice, sampler, mImpl->Sampler) !=
            nri::Result::SUCCESS)
            throw std::runtime_error("NRI scanout sampler creation failed");

        for (auto& frame : mImpl->Frames) {
            nri::DescriptorPoolDesc pool{};
            pool.descriptorSetMaxNum = kDrawsPerFrame;
            pool.textureMaxNum = 11U * kDrawsPerFrame;
            pool.samplerMaxNum = kDrawsPerFrame;
            if (mImpl->Core->CreateDescriptorPool(
                    *nriDevice, pool, frame.Pool) != nri::Result::SUCCESS)
                throw std::runtime_error(
                    "NRI scanout descriptor pool creation failed");
            if (mImpl->Core->AllocateDescriptorSets(
                    *frame.Pool, *mImpl->PipelineLayout, 0,
                    frame.Sets.data(), kDrawsPerFrame, 0) !=
                nri::Result::SUCCESS)
                throw std::runtime_error(
                    "NRI scanout descriptor allocation failed");
            for (nri::DescriptorSet* set : frame.Sets) {
                const nri::UpdateDescriptorRangeDesc update{ set, 11, 0, &mImpl->Sampler, 1 };
                mImpl->Core->UpdateDescriptorRanges(&update, 1);
            }
        }
        mImpl->Reason.clear();
        return true;
    } catch (const std::exception& exception) {
        mImpl->Reason = exception.what();
        return false;
    }
#endif
}

#ifdef ENABLE_OOT3D_NRI
bool NriPicaScanoutPass::Impl::ConfigureTarget(
    VkFormat format, PicaScanoutOrientation orientation,
    VkFormat& formatSlot, nri::Pipeline*& base, nri::Pipeline** overlay,
    nri::Pipeline*& leanBase, nri::Pipeline** leanOverlay) {
    if (formatSlot != VK_FORMAT_UNDEFINED &&
        !Interop->CompleteRecordedWork())
        return false;
    for (nri::Pipeline** slot : {&base, overlay, &leanBase, leanOverlay}) {
        if (slot == nullptr || *slot == nullptr) continue;
        Core->DestroyPipeline(*slot);
        *slot = nullptr;
    }
    try {
        const auto vertex = Compile(Interop->Shaders(),
            BuildPicaScanoutVertexShader(), Renderer::SpirvStage::Vertex,
            "oot3d_nri_pica_scanout.vert");
        const auto fragment = Compile(Interop->Shaders(),
            BuildPicaScanoutFragmentShader(true, std::nullopt, orientation),
            Renderer::SpirvStage::Fragment, "oot3d_nri_pica_scanout.frag");
        // Android (the Quest blends a 2D app's window by its alpha): the displayed picture (base) is
        // opaque; the overlay (the VR HUD panel's UI, blended over it) keeps the UI's own alpha
#if defined(__ANDROID__)
        const auto baseFragment = Compile(Interop->Shaders(),
            BuildPicaScanoutFragmentShader(true, std::nullopt, orientation, true),
            Renderer::SpirvStage::Fragment, "oot3d_nri_pica_scanout_opaque.frag");
#else
        const auto& baseFragment = fragment;
#endif
        std::array<nri::ShaderDesc, 2> shaders{{
            {nri::StageBits::VERTEX_SHADER, vertex.data(),
             vertex.size() * sizeof(uint32_t)},
            {nri::StageBits::FRAGMENT_SHADER, baseFragment.data(),
             baseFragment.size() * sizeof(uint32_t)}}};
        nri::ColorAttachmentDesc color{};
        color.format = nri::nriConvertVKFormatToNRI(format);
        color.colorWriteMask = nri::ColorWriteBits::RGBA;
        if (color.format == nri::Format::UNKNOWN)
            throw std::runtime_error("NRI scanout target format unsupported");
        nri::MultisampleDesc multisample{};
        multisample.sampleMask = 0xFFFFFFFFU;
        multisample.sampleNum = 1;
        nri::GraphicsPipelineDesc pipeline{};
        pipeline.pipelineLayout = PipelineLayout;
        pipeline.inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
        pipeline.rasterization.fillMode = nri::FillMode::SOLID;
        pipeline.rasterization.cullMode = nri::CullMode::NONE;
        pipeline.rasterization.frontCounterClockwise = true;
        pipeline.multisample = &multisample;
        pipeline.outputMerger.colors = &color;
        pipeline.outputMerger.colorNum = 1;
        pipeline.shaders = shaders.data();
        pipeline.shaderNum = static_cast<uint32_t>(shaders.size());
        nri::Device* nriDevice = NriInteropAccess::Device(*Interop);
        pipeline.cache = NriInteropAccess::PipelineCache(*Interop);
        if (Core->CreateGraphicsPipeline(*nriDevice, pipeline, base) !=
            nri::Result::SUCCESS)
            throw std::runtime_error("NRI base scanout pipeline failed");
        // The lean pair (the same states, the shader without the scene effects' code). Optional: without
        // it every draw takes the full shader.
        if (LeanAllowed) try {
            const auto leanFragment = Compile(Interop->Shaders(),
                BuildPicaScanoutLeanFragmentShader(orientation),
                Renderer::SpirvStage::Fragment, "oot3d_nri_pica_scanout_lean.frag");
#if defined(__ANDROID__)
            const auto leanBaseFragment = Compile(Interop->Shaders(),
                BuildPicaScanoutLeanFragmentShader(orientation, true),
                Renderer::SpirvStage::Fragment, "oot3d_nri_pica_scanout_lean_opaque.frag");
#else
            const auto& leanBaseFragment = leanFragment;
#endif
            shaders[1] = {nri::StageBits::FRAGMENT_SHADER, leanBaseFragment.data(),
                          leanBaseFragment.size() * sizeof(uint32_t)};
            if (Core->CreateGraphicsPipeline(*nriDevice, pipeline, leanBase) != nri::Result::SUCCESS)
                leanBase = nullptr;
            if (leanBase != nullptr && leanOverlay != nullptr) {
                nri::ColorAttachmentDesc blended = color;
                blended.blendEnabled = true;
                blended.colorBlend = {nri::BlendFactor::SRC_ALPHA, nri::BlendFactor::ONE_MINUS_SRC_ALPHA,
                                      nri::BlendOp::ADD};
                blended.alphaBlend = {nri::BlendFactor::ONE, nri::BlendFactor::ONE_MINUS_SRC_ALPHA,
                                      nri::BlendOp::ADD};
                nri::GraphicsPipelineDesc overlayPipeline = pipeline;
                overlayPipeline.outputMerger.colors = &blended;
                shaders[1] = {nri::StageBits::FRAGMENT_SHADER, leanFragment.data(),
                              leanFragment.size() * sizeof(uint32_t)};
                if (Core->CreateGraphicsPipeline(*nriDevice, overlayPipeline, *leanOverlay) !=
                    nri::Result::SUCCESS) {
                    *leanOverlay = nullptr;
                    Core->DestroyPipeline(leanBase);
                    leanBase = nullptr;
                }
            }
        } catch (const std::exception& exception) {
            std::fprintf(stderr, "TRIAEVUM scan-out: the lean shader is unavailable (%s): the full one always\n",
                         exception.what());
            if (leanBase != nullptr) Core->DestroyPipeline(leanBase);
            leanBase = nullptr;
            if (leanOverlay != nullptr) *leanOverlay = nullptr;
        }
        if (overlay != nullptr) {
            shaders[1] = {nri::StageBits::FRAGMENT_SHADER, fragment.data(), fragment.size() * sizeof(uint32_t)};
            color.blendEnabled = true;
            color.colorBlend = {nri::BlendFactor::SRC_ALPHA,
                                nri::BlendFactor::ONE_MINUS_SRC_ALPHA,
                                nri::BlendOp::ADD};
            color.alphaBlend = {nri::BlendFactor::ONE,
                                nri::BlendFactor::ONE_MINUS_SRC_ALPHA,
                                nri::BlendOp::ADD};
            if (Core->CreateGraphicsPipeline(*nriDevice, pipeline, *overlay) !=
                nri::Result::SUCCESS)
                throw std::runtime_error("NRI overlay scanout pipeline failed");
        }
        formatSlot = format;
        return true;
    } catch (const std::exception& exception) {
        Reason = exception.what();
        return false;
    }
}
#endif

bool NriPicaScanoutPass::Configure(VkFormat targetFormat) {
    if (mImpl->Reason.size() != 0U ||
        targetFormat == VK_FORMAT_UNDEFINED)
        return false;
    if (mImpl->TargetFormat == targetFormat &&
        PipelineOwnedByNri())
        return true;
#ifndef ENABLE_OOT3D_NRI
    return false;
#else
    return mImpl->ConfigureTarget(
        targetFormat, PicaScanoutOrientation::PhysicalScreen,
        mImpl->TargetFormat, mImpl->BasePipeline,
        &mImpl->OverlayPipeline, mImpl->LeanBasePipeline,
        &mImpl->LeanOverlayPipeline);
#endif
}

bool NriPicaScanoutPass::ConfigureOffscreen(VkFormat targetFormat) {
    if (mImpl->Reason.size() != 0U ||
        targetFormat == VK_FORMAT_UNDEFINED)
        return false;
#ifndef ENABLE_OOT3D_NRI
    return false;
#else
    if (mImpl->OffscreenFormat == targetFormat &&
        mImpl->OffscreenPipeline != nullptr)
        return true;
    return mImpl->ConfigureTarget(
        targetFormat, PicaScanoutOrientation::Surface,
        mImpl->OffscreenFormat, mImpl->OffscreenPipeline, nullptr,
        mImpl->LeanOffscreenPipeline, nullptr);
#endif
}

bool NriPicaScanoutPass::Execute(
    const NriPicaScanoutDesc& desc,
    const EffectPassBarrierPlan& barrierPlan) {
#ifndef ENABLE_OOT3D_NRI
    (void)desc;
    (void)barrierPlan;
    return false;
#else
    const auto* outputBarrier = barrierPlan.Find(
        desc.OffscreenTarget ? EffectResource::SceneComposition
                             : EffectResource::PresentationOutput);
    const VkFormat roleFormat =
        desc.OffscreenTarget ? mImpl->OffscreenFormat : mImpl->TargetFormat;
    if (!(desc.OffscreenTarget
              ? mImpl->OffscreenPipeline != nullptr
              : PipelineOwnedByNri()) ||
        (desc.OffscreenTarget && desc.Overlay) ||
        desc.TargetFormat != roleFormat ||
        desc.CommandBuffer == VK_NULL_HANDLE ||
        desc.TargetImage == VK_NULL_HANDLE ||
        desc.TargetView == VK_NULL_HANDLE ||
        desc.TargetWidth == 0U || desc.TargetHeight == 0U ||
        !barrierPlan.Valid() || outputBarrier == nullptr ||
        !outputBarrier->Managed())
        return false;
    for (VkImage image : desc.InputImages)
        if (image == VK_NULL_HANDLE) return false;

    const uint32_t slot = desc.FrameSlot % kFrameSlots;
    nri::CommandBuffer* command = NriInteropAccess::CommandBuffer(
        *mImpl->Interop, desc.FrameSlot);
    auto& frame = mImpl->Frames[slot];
    if (command == nullptr || frame.Pool == nullptr) return false;
    if (frame.FrameId != desc.FrameId) {
        frame.FrameId = desc.FrameId;
        frame.Used = 0;
    }
    if (frame.Used >= frame.Sets.size()) return false;

    if (!mImpl->Interop->WrapTexture(
            desc.TargetImage, desc.TargetFormat, VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, desc.TargetWidth,
            desc.TargetHeight))
        return false;
    nri::Descriptor* colorAttachment =
        NriInteropAccess::ColorAttachmentView(
            *mImpl->Interop, desc.TargetImage);
    if (colorAttachment == nullptr) return false;

    std::array<nri::Descriptor*, 11> textures{};
    for (uint32_t i = 0; i < textures.size(); ++i) {
        if (!mImpl->Interop->WrapTexture(
                desc.InputImages[i], desc.InputFormats[i],
                VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_SAMPLED_BIT,
                desc.Push.InvWidth > 0.0F
                    ? static_cast<uint32_t>(1.0F / desc.Push.InvWidth)
                    : 1U,
                desc.Push.InvHeight > 0.0F
                    ? static_cast<uint32_t>(1.0F / desc.Push.InvHeight)
                    : 1U))
            return false;
        textures[i] = NriInteropAccess::TextureView(
            *mImpl->Interop, desc.InputImages[i], false);
        if (textures[i] == nullptr) return false;
    }

    const uintptr_t target =
        reinterpret_cast<uintptr_t>(desc.TargetImage);
    if (!desc.Overlay && !desc.KeepTarget) {
        mImpl->TargetStates.Forget(target);
    } else if (!mImpl->TargetStates.Find(target).has_value()) {
        mImpl->TargetStates.Commit(
            {target, {}, {ResourceAccess::Present, 0}});
    }
    mImpl->LastBarrierExecution = barrierPlan.BeginExecution();
    const auto writable = mImpl->TargetStates.PlanTransition(
        target, {outputBarrier->DispatchAccess, 0});
    // The host waits for swapchain acquisition at COLOR_ATTACHMENT. Chain the
    // layout transition to that same stage before clearing/reusing the image;
    // a NONE -> COLOR transition could otherwise run while it is still shown.
    const NriTextureTransitionDesc acquiredTarget{
        desc.TargetImage, writable, 0, 0, nri::StageBits::COLOR_ATTACHMENT};
    if (!NriInteropAccess::CmdTextureBarriers(
            *mImpl->Interop, desc.FrameSlot, &acquiredTarget, 1))
        return false;
    mImpl->LastBarrierExecution.RecordGraphTransition(writable);
    mImpl->TargetStates.Commit(writable);

    nri::DescriptorSet* set = frame.Sets[frame.Used++];
    std::array<nri::UpdateDescriptorRangeDesc, 11> updates{};
    for (uint32_t i = 0; i < updates.size(); ++i)
        updates[i] = {set, i, 0, &textures[i], 1};
    mImpl->Core->UpdateDescriptorRanges(
        updates.data(), static_cast<uint32_t>(updates.size()));

    nri::AttachmentDesc attachment{};
    attachment.descriptor = colorAttachment;
    attachment.clearValue.color.f = {
        desc.ClearColor[0], desc.ClearColor[1],
        desc.ClearColor[2], desc.ClearColor[3]};
    attachment.loadOp =
        desc.Overlay || desc.LoadExisting || desc.KeepTarget ? nri::LoadOp::LOAD : nri::LoadOp::CLEAR;
    if (mImpl->DiagnosticSolid && !desc.OffscreenTarget) {
        attachment.loadOp = nri::LoadOp::CLEAR;
        attachment.clearValue.color.f = {0.0F, 1.0F, 0.0F, 1.0F};
    }
    attachment.storeOp = nri::StoreOp::STORE;
    attachment.resolveOp = nri::ResolveOp::AVERAGE;
    nri::RenderingDesc rendering{};
    rendering.colors = &attachment;
    rendering.colorNum = 1;
    mImpl->Core->CmdSetDescriptorPool(*command, *frame.Pool);
    mImpl->Core->CmdBeginRendering(*command, rendering);
    PassMap::Pass(desc.OffscreenTarget ? "scan-out (offscreen)" : desc.Overlay ? "scan-out (overlay)" : "scan-out",
                  desc.TargetWidth, desc.TargetHeight, desc.TargetWidth, desc.TargetHeight,
                  attachment.loadOp == nri::LoadOp::CLEAR ? PassMap::Op::Clear : PassMap::Op::Load, PassMap::Op::Store,
                  PassMap::Op::None, PassMap::Op::None);
    if (!mImpl->DiagnosticSolid || desc.OffscreenTarget) {
        mImpl->Core->CmdSetPipelineLayout(
            *command, nri::BindPoint::GRAPHICS, *mImpl->PipelineLayout);
        const bool lean = PicaScanoutComposesNoEffect(desc.Push) &&
            (desc.OffscreenTarget ? mImpl->LeanOffscreenPipeline != nullptr
                                  : mImpl->LeanBasePipeline != nullptr && mImpl->LeanOverlayPipeline != nullptr);
        nri::Pipeline* pipeline = desc.OffscreenTarget
            ? (lean ? mImpl->LeanOffscreenPipeline : mImpl->OffscreenPipeline)
            : desc.Overlay ? (lean ? mImpl->LeanOverlayPipeline : mImpl->OverlayPipeline)
                           : (lean ? mImpl->LeanBasePipeline : mImpl->BasePipeline);
        mImpl->Core->CmdSetPipeline(*command, *pipeline);
        const nri::SetDescriptorSetDesc setDesc{
            0, set, nri::BindPoint::GRAPHICS};
        mImpl->Core->CmdSetDescriptorSet(*command, setDesc);
        const nri::SetRootConstantsDesc constants{
            0, &desc.Push, sizeof(desc.Push)};
        mImpl->Core->CmdSetRootConstants(*command, constants);
        const nri::Viewport viewport{
            desc.ViewportX, desc.ViewportY,
            desc.ViewportWidth, desc.ViewportHeight,
            0.0F, 1.0F, true};
        const auto toRect = [](int32_t x, int32_t y, uint32_t width, uint32_t height) {
            constexpr int32_t low = std::numeric_limits<int16_t>::min(), high = std::numeric_limits<int16_t>::max();
            return nri::Rect{static_cast<int16_t>(std::clamp(x, low, high)),
                             static_cast<int16_t>(std::clamp(y, low, high)),
                             static_cast<nri::Dim_t>(width), static_cast<nri::Dim_t>(height)};
        };
        mImpl->Core->CmdSetViewports(*command, &viewport, 1);
        const nri::DrawDesc draw{3, 1, 0, 0};
        // VR: one draw per eye's part when the parts are given (what lies between them is never shown)
        const uint32_t parts = std::min<uint32_t>(desc.ScissorPartCount, static_cast<uint32_t>(desc.ScissorParts.size()));
        for (uint32_t part = 0; part < std::max(parts, 1U); ++part) {
            const VkRect2D rect = parts != 0U
                ? desc.ScissorParts[part]
                : VkRect2D{{desc.ScissorX, desc.ScissorY}, {desc.ScissorWidth, desc.ScissorHeight}};
            if (rect.extent.width == 0U || rect.extent.height == 0U) continue;
            const nri::Rect scissor = toRect(rect.offset.x, rect.offset.y, rect.extent.width, rect.extent.height);
            mImpl->Core->CmdSetScissors(*command, &scissor, 1);
            mImpl->Core->CmdDraw(*command, draw);
        }
        if (desc.Again && desc.AgainScissor.extent.width != 0U && desc.AgainScissor.extent.height != 0U) {
            const nri::Viewport again{desc.AgainViewport[0], desc.AgainViewport[1], desc.AgainViewport[2],
                                      desc.AgainViewport[3], 0.0F, 1.0F, true};
            const nri::Rect scissor = toRect(desc.AgainScissor.offset.x, desc.AgainScissor.offset.y,
                                             desc.AgainScissor.extent.width, desc.AgainScissor.extent.height);
            mImpl->Core->CmdSetViewports(*command, &again, 1);
            mImpl->Core->CmdSetScissors(*command, &scissor, 1);
            mImpl->Core->CmdDraw(*command, draw);
        }
    }
    mImpl->Core->CmdEndRendering(*command);

    const auto presentable = mImpl->TargetStates.PlanTransition(
        target, {outputBarrier->CompletionAccess, 0});
    if (!NriInteropAccess::CmdTextureBarrier(
            *mImpl->Interop, desc.FrameSlot, desc.TargetImage, presentable))
        return false;
    mImpl->LastBarrierExecution.RecordGraphTransition(presentable);
    mImpl->TargetStates.Commit(presentable);
    return true;
#endif
}

void NriPicaScanoutPass::ResetTargets() {
    mImpl->TargetStates.Clear();
    mImpl->LastBarrierExecution = {};
#ifdef ENABLE_OOT3D_NRI
    for (auto& frame : mImpl->Frames) {
        frame.FrameId = std::numeric_limits<uint64_t>::max();
        frame.Used = 0;
    }
#endif
}

void NriPicaScanoutPass::Shutdown() {
    ResetTargets();
#ifdef ENABLE_OOT3D_NRI
    if (mImpl->Core != nullptr) {
        for (auto& frame : mImpl->Frames)
            if (frame.Pool != nullptr)
                mImpl->Core->DestroyDescriptorPool(frame.Pool);
        if (mImpl->BasePipeline != nullptr)
            mImpl->Core->DestroyPipeline(mImpl->BasePipeline);
        if (mImpl->OverlayPipeline != nullptr)
            mImpl->Core->DestroyPipeline(mImpl->OverlayPipeline);
        if (mImpl->OffscreenPipeline != nullptr)
            mImpl->Core->DestroyPipeline(mImpl->OffscreenPipeline);
        for (nri::Pipeline* lean : {mImpl->LeanBasePipeline, mImpl->LeanOverlayPipeline,
                                    mImpl->LeanOffscreenPipeline})
            if (lean != nullptr) mImpl->Core->DestroyPipeline(lean);
        if (mImpl->Sampler != nullptr)
            mImpl->Core->DestroyDescriptor(mImpl->Sampler);
        if (mImpl->PipelineLayout != nullptr)
            mImpl->Core->DestroyPipelineLayout(mImpl->PipelineLayout);
    }
#endif
    *mImpl = {};
    mImpl->Reason = "NRI PICA scanout is not initialized";
}

bool NriPicaScanoutPass::Available() const {
    return mImpl->Reason.empty() && PipelineOwnedByNri();
}
bool NriPicaScanoutPass::PipelineOwnedByNri() const {
#ifdef ENABLE_OOT3D_NRI
    return mImpl->BasePipeline != nullptr &&
           mImpl->OverlayPipeline != nullptr &&
           mImpl->PipelineLayout != nullptr;
#else
    return false;
#endif
}
bool NriPicaScanoutPass::DescriptorsOwnedByNri() const {
#ifdef ENABLE_OOT3D_NRI
    return mImpl->Sampler != nullptr &&
           mImpl->Frames[0].Pool != nullptr &&
           mImpl->Frames[1].Pool != nullptr;
#else
    return false;
#endif
}
const EffectPassBarrierExecution& NriPicaScanoutPass::LastBarrierExecution()
    const {
    return mImpl->LastBarrierExecution;
}
const std::string& NriPicaScanoutPass::UnavailableReason() const {
    return mImpl->Reason;
}

} // namespace Fast::Extension

#endif
