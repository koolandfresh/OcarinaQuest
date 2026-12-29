// Native PICA on Vulkan: shader modules, programs, pipelines and prewarm.
#ifdef ENABLE_OOT3D_VULKAN
#include "gfx_vulkan_pica_internal.h"
#include "fast/renderer3ds/pica_vrs.h"
#include "fast/renderer3ds/pica_spirv_bindings.h"
#include "fast/renderer3ds/pica_spirv_hand_depth.h"
#include "fast/renderer3ds/pica_spirv_shading_rate.h"
#include "fast/extension/pica_builtin_fragment_families.h"
#include "fast/extension/pica_pipeline_preparation.h"
#include "fast/vr/vr_head.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/resource.h>
#endif

namespace Fast {

namespace {
// The eyes' fragment program as foveation needs it: its derivatives per pixel, whatever the fragment's
// shading rate (pica_spirv_shading_rate.h) - for the draw's own module and for the pipelines made ahead
// of play alike, so both ask the driver for the same thing. Without foveation, the module as it is.
// TRIAEVUM_VR_FOVEATION_LOD=0: as it is with foveation too (a coarse fragment then samples a coarser level).
std::atomic<uint32_t> gEyeFragmentsAsked{0U}, gEyeFragmentsChanged{0U};   // With foveation: programs, and those with derivatives
std::vector<uint32_t> EyeFragmentSpirv(std::span<const uint32_t> spirv) {
    static const bool perPixel = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FOVEATION_LOD");
        return value == nullptr || value[0] != '0';
    }();
    if (perPixel && Renderer3ds::PicaVrs::Foveation()) {
        auto changed = Renderer3ds::ScalePicaSpirvDerivativesByShadingRate(spirv);
        gEyeFragmentsAsked.fetch_add(1U, std::memory_order_relaxed);
        if (changed.size() != spirv.size()) {
            // Said once: the proof in a log that foveation's change is in the compiled programs
            if (gEyeFragmentsChanged.fetch_add(1U, std::memory_order_relaxed) == 0U)
                SPDLOG_WARN("Foveation: the eyes' fragment programs take their derivatives per pixel (in the compiled program, "
                            "{} words become {})", spirv.size(), changed.size());
        }
        return changed;
    }
    return {spirv.begin(), spirv.end()};
}

// The renderer's own ("raw") PICA pipeline, from its parts: one function for the draw that needs it
// (GetOrCreateNativePicaPipeline) and for the pipelines made ahead of play (RunPicaPipelineWarm), so
// that what is made ahead is what the driver's cache is asked for later.
struct NativePicaVulkanPipelineParts {
    VkShaderModule Vertex = VK_NULL_HANDLE;
    VkShaderModule Fragment = VK_NULL_HANDLE;
    std::span<const VkVertexInputBindingDescription> Bindings;
    std::span<const VkVertexInputAttributeDescription> Attributes;
    VkPrimitiveTopology Topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const Renderer3ds::NriPicaGraphicsPipelineDesc* State = nullptr;
    VkPipelineLayout Layout = VK_NULL_HANDLE;
    VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
    bool DynamicRendering = false;
    VkRenderPass RenderPass = VK_NULL_HANDLE;   // Without dynamic rendering
};

VkResult CreateNativePicaVulkanPipeline(VkDevice device, VkPipelineCache cache,
                                        const NativePicaVulkanPipelineParts& parts, VkPipeline* pipeline) {
    const auto& resolvedState = *parts.State;
    const VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
         VK_SHADER_STAGE_VERTEX_BIT, parts.Vertex, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
         VK_SHADER_STAGE_FRAGMENT_BIT, parts.Fragment, "main", nullptr},
    };
    VkPipelineVertexInputStateCreateInfo vertexInput{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertexInput.vertexBindingDescriptionCount =
        static_cast<uint32_t>(parts.Bindings.size());
    vertexInput.pVertexBindingDescriptions = parts.Bindings.data();
    vertexInput.vertexAttributeDescriptionCount =
        static_cast<uint32_t>(parts.Attributes.size());
    vertexInput.pVertexAttributeDescriptions = parts.Attributes.data();
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    inputAssembly.topology = parts.Topology;
    VkPipelineViewportStateCreateInfo viewport{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterization{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.lineWidth = 1.0F;
    rasterization.cullMode = resolvedState.CullMode;
    rasterization.frontFace = resolvedState.FrontFace;
    rasterization.depthClampEnable = Renderer3ds::PicaVrs::DepthClamp() ? VK_TRUE : VK_FALSE;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = resolvedState.Samples;
    multisample.alphaToCoverageEnable = resolvedState.AlphaToCoverage;
    VkPipelineDepthStencilStateCreateInfo depthStencil{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depthStencil.depthTestEnable = resolvedState.DepthTest;
    depthStencil.depthWriteEnable = resolvedState.DepthWrite;
    depthStencil.depthCompareOp = resolvedState.DepthCompare;
    depthStencil.stencilTestEnable = resolvedState.StencilTest;
    depthStencil.front = resolvedState.FrontStencil;
    depthStencil.back = resolvedState.BackStencil;
    const auto& colorAttachments = resolvedState.Colors;
    const uint32_t colorAttachmentCount = resolvedState.ColorAttachmentCount;
    VkPipelineColorBlendStateCreateInfo colorBlend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    colorBlend.logicOpEnable = resolvedState.LogicOpEnabled;
    colorBlend.logicOp = resolvedState.LogicOp;
    colorBlend.attachmentCount = colorAttachmentCount;
    colorBlend.pAttachments = colorAttachments.data();
    // The fragment shading rate is dynamic only with VRS on (pica_vrs.h).
    const VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT,
                                         VK_DYNAMIC_STATE_SCISSOR,
                                         VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                                         VK_DYNAMIC_STATE_FRAGMENT_SHADING_RATE_KHR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount =
        static_cast<uint32_t>(std::size(dynamicStates)) - (Renderer3ds::PicaVrs::Dynamic() ? 0U : 1U);
    dynamic.pDynamicStates = dynamicStates;
    VkGraphicsPipelineCreateInfo pipelineInfo{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipelineInfo.stageCount = static_cast<uint32_t>(std::size(stages));
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewport;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamic;
    pipelineInfo.layout = parts.Layout;
    const auto& renderingColorFormats = resolvedState.ColorFormats;
    VkPipelineRenderingCreateInfoKHR rendering{
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
    if (parts.DynamicRendering) {
        rendering.colorAttachmentCount = colorAttachmentCount;
        rendering.pColorAttachmentFormats =
            renderingColorFormats.data();
        rendering.depthAttachmentFormat = parts.DepthFormat;
        if (parts.DepthFormat == VK_FORMAT_D16_UNORM_S8_UINT ||
            parts.DepthFormat == VK_FORMAT_D24_UNORM_S8_UINT ||
            parts.DepthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT)
            rendering.stencilAttachmentFormat = parts.DepthFormat;
        pipelineInfo.pNext = &rendering;
        pipelineInfo.renderPass = VK_NULL_HANDLE;
        // VR foveation (pica_vrs.h): the eyes' scopes have a rate attachment
        if (Renderer3ds::PicaVrs::Foveation())
            pipelineInfo.flags |= VK_PIPELINE_CREATE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;
    } else {
        pipelineInfo.renderPass = parts.RenderPass;
    }
    return vkCreateGraphicsPipelines(device, cache, 1, &pipelineInfo, nullptr, pipeline);
}

// TRIAEVUM_VR_EYE_PIPELINE_WAIT_MS: how long a draw waits for its pipeline's job before it is left out (3 ms:
// the driver's cache serves one in ~1.5 ms on the Quest; a compile takes ~0.4 s); at most twice that a picture
double EyePipelineWaitMs() {
    static const double value = [] {
        const char* text = std::getenv("TRIAEVUM_VR_EYE_PIPELINE_WAIT_MS");
        const double parsed = text != nullptr ? std::strtod(text, nullptr) : 3.0;
        return std::isfinite(parsed) ? std::clamp(parsed, 0.0, 1000.0) : 3.0;
    }();
    return value;
}
} // namespace

// One of the eyes' pipelines made by the worker: owned copies of what CreateNativePicaVulkanPipeline reads
// (the programs' modules live as long as their programs, which FinishEyePipelineJobs outlasts)
struct GfxRenderingAPIVulkan::EyePipelineJob {
    std::vector<VkVertexInputBindingDescription> Bindings;
    std::vector<VkVertexInputAttributeDescription> Attributes;
    Renderer3ds::NriPicaGraphicsPipelineDesc State;
    NativePicaVulkanPipelineParts Parts;
    bool Listed = false;   // In the recipes: made ahead of play, or due to be
    std::chrono::steady_clock::time_point Asked;
    bool Taken = false;   // Under mEyePipelineMutex: the worker has it - it will be Done
    // The worker's, read once Done
    std::atomic<bool> Done{false};
    VkPipeline Pipeline = VK_NULL_HANDLE;
    VkResult Result = VK_INCOMPLETE;
    double Milliseconds = 0.0;
    uint32_t LeftOut = 0U;   // Render thread: the draws left out meanwhile
};

// TRIAEVUM_VR_EYE_PIPELINES_BACKGROUND=0: the eyes' pipelines made where their draw needs them.
// TRIAEVUM_VR_EYE_PIPELINE_TEST_DELAY_MS=<ms> (tests): the worker waits that long before each, as a compile would.
bool GfxRenderingAPIVulkan::EyePipelinesInBackground() const {
    static const bool on = [] {
        const char* value = std::getenv("TRIAEVUM_VR_EYE_PIPELINES_BACKGROUND");
        return value == nullptr || value[0] != '0';
    }();
    return on && mNativePicaPipelineEyesOnly && mPreparationQueue != nullptr;
}

bool GfxRenderingAPIVulkan::AwaitEyePipeline(Renderer3ds::PicaDevicePipelineRecord& record, bool mayLeaveOut) {
    const auto found = mEyePipelineJobs.find(record.Id.Value);
    if (found == mEyePipelineJobs.end()) return record.Vulkan != VK_NULL_HANDLE;
    const auto job = found->second;
    if (!job->Done.load(std::memory_order_acquire)) {
        using Clock = std::chrono::steady_clock;
        if (mEyePipelineWaitFrame != mFrameCounter) mEyePipelineWaitFrame = mFrameCounter, mEyePipelineWaitedMs = 0.0;
        const double budget = mayLeaveOut ? std::min(EyePipelineWaitMs(), 2.0 * EyePipelineWaitMs() - mEyePipelineWaitedMs)
                                          : 1.0e9;
        if (budget > 0.0) {
            const auto start = Clock::now();
            std::unique_lock lock(mEyePipelineMutex);
            mEyePipelineDone.wait_for(lock, std::chrono::duration<double, std::milli>(budget),
                                      [&] { return job->Done.load(std::memory_order_acquire); });
            mEyePipelineWaitedMs += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        }
        if (!job->Done.load(std::memory_order_acquire)) {
            ++job->LeftOut;
            return false;
        }
    }
    mEyePipelineJobs.erase(found);
    if (job->Result != VK_SUCCESS || job->Pipeline == VK_NULL_HANDLE) {
        // The draw makes it itself then, and says why it fails
        SPDLOG_WARN("Eye pipeline: the background job failed ({}); made where the draw needs it", static_cast<int>(job->Result));
        return false;
    }
    record.Vulkan = job->Pipeline;
    ++mNativePicaVulkanPipelineCreations;
    ++mEyePipelinesMadeAside;
    // One the driver's cache already held takes about 1.5 ms on the Quest, a compiled one 0.4 s
    if (job->Milliseconds > 4.0) ++mNativePicaVulkanPipelineCompiles, ++mEyePipelinesCompiledAside;
    if (job->Milliseconds > 15.0 || job->LeftOut != 0U)
        SPDLOG_WARN("Eye pipeline made aside: {:.0f} ms ({} in the recipes), ready {:.0f} ms after it was asked for; its "
                    "draw left out {} times meanwhile", job->Milliseconds, job->Listed ? "listed" : "not listed",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - job->Asked).count(),
                    job->LeftOut);
    return true;
}

void GfxRenderingAPIVulkan::NoteEyeDrawLeftOut() {
    ++mEyeDrawsLeftOut;
    // A line every 10 s while draws are left out
    static auto told = std::chrono::steady_clock::now();
    static uint64_t toldLeftOut = 0U;
    const auto now = std::chrono::steady_clock::now();
    if (now - told >= std::chrono::seconds(10)) {
        SPDLOG_WARN("Eye pipelines: {} draws left out in {:.0f} s while their pipelines were made aside ({} made aside so far, "
                    "{} compiled by the driver)", mEyeDrawsLeftOut - toldLeftOut,
                    std::chrono::duration<double>(now - told).count(), mEyePipelinesMadeAside, mEyePipelinesCompiledAside);
        told = now, toldLeftOut = mEyeDrawsLeftOut;
    }
}

void GfxRenderingAPIVulkan::FinishEyePipelineJobs() {
    if (mEyePipelineJobs.empty()) return;
    std::unique_lock lock(mEyePipelineMutex);
    // The queued ones are not made; the one the worker has is waited for, and what was made is destroyed
    mEyePipelineQueue.clear();
    for (auto& [id, job] : mEyePipelineJobs) {
        (void)id;
        mEyePipelineDone.wait(lock, [&] { return !job->Taken || job->Done.load(); });
        if (job->Done.load() && job->Pipeline != VK_NULL_HANDLE) vkDestroyPipeline(mDevice, job->Pipeline, nullptr);
    }
    lock.unlock();
    mEyePipelineJobs.clear();
}

// TRIAEVUM_VR_EYE_PIPELINE_WORKERS=<1..4> (2): the threads making them. With one, a pipeline the driver's cache
// holds (a millisecond) waits behind every compile queued before it (0.4 s each on the Quest), and draws can be
// left out for many seconds while 1 ms pipelines wait their turn.
void GfxRenderingAPIVulkan::StartEyePipelineWorker() {
    if (!mEyePipelineThreads.empty()) return;
    static const int workers = [] {
        const char* text = std::getenv("TRIAEVUM_VR_EYE_PIPELINE_WORKERS");
        const int parsed = text != nullptr ? std::atoi(text) : 2;
        return std::clamp(parsed, 1, 4);
    }();
    for (int worker = 0; worker < workers; ++worker) mEyePipelineThreads.emplace_back([this] {
        static const double testDelayMs = [] {
            const char* text = std::getenv("TRIAEVUM_VR_EYE_PIPELINE_TEST_DELAY_MS");
            return text != nullptr ? std::max(0.0, std::strtod(text, nullptr)) : 0.0;
        }();
        for (;;) {
            std::shared_ptr<EyePipelineJob> job;
            {
                std::unique_lock lock(mEyePipelineMutex);
                mEyePipelineWake.wait(lock, [&] { return mEyePipelineStop || !mEyePipelineQueue.empty(); });
                if (mEyePipelineQueue.empty()) return;   // Stopping
                job = std::move(mEyePipelineQueue.front());
                mEyePipelineQueue.pop_front();
                job->Taken = true;
            }
            if (testDelayMs > 0.0) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(testDelayMs));
            const auto start = std::chrono::steady_clock::now();
            VkPipeline pipeline = VK_NULL_HANDLE;
            const VkResult result = CreateNativePicaVulkanPipeline(mDevice, mPipelineCache, job->Parts, &pipeline);
            job->Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() + testDelayMs;
            job->Pipeline = result == VK_SUCCESS ? pipeline : VK_NULL_HANDLE;
            job->Result = result;
            {
                std::scoped_lock lock(mEyePipelineMutex);
                job->Done.store(true, std::memory_order_release);
            }
            mEyePipelineDone.notify_all();
        }
    });
}

void GfxRenderingAPIVulkan::StopEyePipelineWorker() {
    FinishEyePipelineJobs();
    {
        std::scoped_lock lock(mEyePipelineMutex);
        mEyePipelineStop = true;
    }
    mEyePipelineWake.notify_all();
    for (auto& thread : mEyePipelineThreads)
        if (thread.joinable()) thread.join();
    mEyePipelineThreads.clear();
    mEyePipelineStop = false;
}

void GfxRenderingAPIVulkan::EnsureNativePicaVulkanShaderModules(
    const GfxNativePicaDrawView& draw, NativePicaShaderProgram& shader) {
    if (shader.VertexShader != VK_NULL_HANDLE && shader.FragmentShader != VK_NULL_HANDLE) {
        if (draw.HandDepthPerPixel && shader.HandDepthFragmentShader == VK_NULL_HANDLE)
            shader.HandDepthFragmentShader = CreateShaderModuleFromSpirv(EyeFragmentSpirv(Renderer3ds::WritePicaSpirvHandDepth(
                ResolveNativePicaShaderSpirv(draw.FragmentShaderSource, Extension::PicaAotShaderStage::Fragment, false,
                                             "native_pica_fallback.frag"))));
        return;
    }
    if (shader.VertexShader != VK_NULL_HANDLE || shader.FragmentShader != VK_NULL_HANDLE)
        throw std::logic_error("partial native PICA Vulkan shader ownership");
    // NRI consumes SPIR-V directly. The combined-sampler program and Vulkan
    // modules belong exclusively to a draw that actually needs the fallback.
    const auto fragment = ResolveNativePicaShaderSpirv(draw.FragmentShaderSource,
        Extension::PicaAotShaderStage::Fragment, false, "native_pica_fallback.frag");
    const auto vertex = CreateShaderModuleFromSpirv(shader.NriVertexSpirv);
    VkShaderModule fragmentModule = VK_NULL_HANDLE;
    try {
        fragmentModule = CreateShaderModuleFromSpirv(EyeFragmentSpirv(fragment));
    } catch (...) {
        vkDestroyShaderModule(mDevice, vertex, nullptr);
        throw;
    }
    shader.VertexShader = vertex;
    shader.FragmentShader = fragmentModule;
    ++mNativePicaVulkanShaderPairCreations;
    if (draw.HandDepthPerPixel)
        shader.HandDepthFragmentShader = CreateShaderModuleFromSpirv(EyeFragmentSpirv(Renderer3ds::WritePicaSpirvHandDepth(fragment)));
}

void GfxRenderingAPIVulkan::PrepareNativePicaProgram(NativePicaProgramPreparation& preparation) {
    // Owned inputs only; the render thread adopts the results.
    try {
        if (preparation.ResolveVertex)
            preparation.VertexSpirv = ResolveNativePicaShaderSpirv(
                preparation.VertexSource, Extension::PicaAotShaderStage::Vertex, true,
                (preparation.Stem + ".vert").c_str());
    } catch (const std::exception& exception) {
        preparation.CompileError = exception.what();
        preparation.ResolveVertex = false;
        preparation.Nri = false;
        preparation.VertexSource = "!";
        return;
    }
    if (!preparation.Nri) return;
    const auto nriVariant = Extension::BuildPicaNriFragmentShaderVariant(preparation.FragmentSource);
    preparation.NriApplied = nriVariant.Applied;
    if (!nriVariant.Applied) {
        preparation.NriError = nriVariant.Error;
        return;
    }
    preparation.NriFragmentSource = nriVariant.Source;
    try {
        preparation.NriFragmentSpirv = ResolveNativePicaShaderSpirv(
            nriVariant.Source, Extension::PicaAotShaderStage::NriFragment, false,
            (preparation.Stem + "_nri.frag").c_str());
    } catch (const std::exception& exception) {
        preparation.CompileError = exception.what();
    }
}

bool GfxRenderingAPIVulkan::AdoptNativePicaProgram(NativePicaShaderProgram& shader, bool complete) {
    const auto preparation = shader.Preparation;
    if (preparation == nullptr) return true;
    if (preparation->Task != nullptr && !preparation->Task->Done()) {
        if (!complete) return false;
        const auto start = std::chrono::steady_clock::now();
        mPreparationQueue->Complete(*preparation->Task);
        const double milliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        mNativePicaPreparationCounters.CompleteMilliseconds += milliseconds;
        mNativePicaPreparationCounters.MaximumCompleteMilliseconds =
            std::max(mNativePicaPreparationCounters.MaximumCompleteMilliseconds, milliseconds);
    }
    shader.Preparation.reset();
    // A vertex program that cannot be compiled has no draw (as before).
    if (preparation->VertexSource == "!") throw std::runtime_error(preparation->CompileError);
    if (preparation->ResolveVertex) shader.NriVertexSpirv = std::move(preparation->VertexSpirv);
    if (!preparation->Nri) return true;
    if (!preparation->NriApplied) {
        SPDLOG_WARN("NRI PICA shader contract unavailable for {}: {}",
                    preparation->Stem, preparation->NriError);
        return true;
    }
    shader.NriFragmentSource = Extension::IdentifyPicaAotShaderSource(preparation->NriFragmentSource);
    mPicaEffectiveShaderInventory.Observe(
        Extension::PicaAotShaderStage::NriFragment, preparation->NriFragmentSource,
        preparation->DescriptorSchemaVersion, preparation->CanonicalPipelineId,
        preparation->FragmentShaderKey, preparation->SettingsRevision);
    if (!preparation->CompileError.empty()) {
        if (mPicaAotShaderStrict) throw std::runtime_error(preparation->CompileError);
        SPDLOG_WARN("NRI PICA shader contract compile failed for {}: {}",
                    preparation->Stem, preparation->CompileError);
        return true;
    }
    shader.NriFragmentSpirv = std::move(preparation->NriFragmentSpirv);
    shader.NriDescriptorContract = true;
    return true;
}

Renderer3ds::PicaDevicePipelineRecord& GfxRenderingAPIVulkan::GetOrCreateNativePicaPipeline(
    const GfxNativePicaDrawView& draw,
    NativePicaShaderProgram& shader, bool writesReactiveMask,
    Extension::PicaShaderDomain domain,
    Extension::PicaShaderInstrumentationFeature requestedFeatures,
    Extension::PicaShaderInstrumentationFeature appliedFeatures,
    bool recordInventory, bool outlineOcclusionOnly, bool requireVulkan,
    NativePicaPipelineAcquisition acquisition, bool* pending) {
    if (pending != nullptr) *pending = false;
    mEyePipelinePending = false;
    // The draw's pipeline as the shipped recipes describe one (the inventory's entry)
    const auto describe = [&] {
        auto entry = Extension::DescribePicaGraphicsPipelineDraw(draw);
        entry.DescriptorSchemaVersion =
            draw.CanonicalDescriptorSchemaVersion;
        entry.Domain = domain == Extension::PicaShaderDomain::Canonical
            ? Extension::PicaGraphicsPipelineDomain::Canonical
            : Extension::PicaGraphicsPipelineDomain::Instrumented;
        entry.VertexShaderKey = draw.VertexShaderKey;
        entry.FragmentShaderKey = draw.FragmentShaderKey;
        entry.VertexSource = shader.VertexSource;
        entry.FragmentSource = shader.FragmentSource;
        entry.NriFragmentSource = shader.NriFragmentSource;
        entry.NriFragmentAvailable = shader.NriDescriptorContract;
        entry.RequestedFeatures = requestedFeatures;
        entry.AppliedFeatures = appliedFeatures;
        entry.AttachmentRequirementsKey =
            ActivePicaAttachmentRequirements().Key();
        entry.SampleCount =
            static_cast<uint8_t>(mNativePicaSampleCount);
        entry.WritesReactiveMask = writesReactiveMask;
        entry.OutlineOcclusionOnly = outlineOcclusionOnly;
        entry.ShaderOutputs = shader.FragmentOutputs;
        return entry;
    };
    if (recordInventory && mPicaPipelineInventory.Enabled())
        mPicaPipelineInventory.Observe(describe(), draw.CanonicalPipelineId, mFrameGraphicsSettingsRevision);
    auto resolvedState = Extension::BuildPicaNriPipelineState(
        draw, shader.FragmentOutputs, ActivePicaAttachmentRequirements(),
        mNativePicaSampleCount, mDepthFormat, writesReactiveMask, outlineOcclusionOnly,
        mNativePicaDrawGeometryGuideAtReset, requestedFeatures, shader.EffectBlock);
    // The superset program declares every guide output; the attachments its
    // specialized program does not declare stay untouched, as they do there.
    for (size_t location = 1U; location < resolvedState.Colors.size(); ++location)
        if ((shader.DeclaredOutputs & (1U << location)) == 0U) resolvedState.Colors[location].colorWriteMask = 0U;
    // Opaque depth prepass eligibility of the resolved state (FlushNativePicaPrepass).
    uint64_t prepassSignature = 0;
    uint8_t prepassIneligible = 0;
    {
        const VkCompareOp compare = resolvedState.DepthCompare;
        bool blends = false;
        uint64_t masks = 0;
        for (size_t location = 0; location < resolvedState.Colors.size(); ++location) {
            // ONE/ZERO with ADD replaces the destination exactly (no read).
            const auto& state = resolvedState.Colors[location];
            const bool replaces = state.colorBlendOp == VK_BLEND_OP_ADD && state.alphaBlendOp == VK_BLEND_OP_ADD &&
                state.srcColorBlendFactor == VK_BLEND_FACTOR_ONE && state.dstColorBlendFactor == VK_BLEND_FACTOR_ZERO &&
                state.srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE && state.dstAlphaBlendFactor == VK_BLEND_FACTOR_ZERO;
            blends = blends || (state.blendEnable != VK_FALSE && state.colorWriteMask != 0U && !replaces);
            masks |= static_cast<uint64_t>(resolvedState.Colors[location].colorWriteMask & 0xfU) << (4U * location);
        }
        if (!resolvedState.DepthTest || !resolvedState.DepthWrite) prepassIneligible = 1;
        else if (compare != VK_COMPARE_OP_LESS_OR_EQUAL && compare != VK_COMPARE_OP_GREATER_OR_EQUAL &&
                 compare != VK_COMPARE_OP_LESS && compare != VK_COMPARE_OP_GREATER)
            prepassIneligible = 4;
        else if (resolvedState.StencilTest) prepassIneligible = 5;
        else if (blends) prepassIneligible = 6;
        else if (resolvedState.LogicOpEnabled && resolvedState.LogicOp != VK_LOGIC_OP_COPY) prepassIneligible = 7;
        else if (resolvedState.AlphaToCoverage || resolvedState.Samples != VK_SAMPLE_COUNT_1_BIT) prepassIneligible = 8;
        // Strict compare without culling: a two-sided surface drawn as two
        // coincident triangles of one draw has two fragments at the same depth
        // per pixel, where LESS keeps the first and the EQUAL pass the last.
        else if ((compare == VK_COMPARE_OP_LESS || compare == VK_COMPARE_OP_GREATER) &&
                 resolvedState.CullMode == VK_CULL_MODE_NONE)
            prepassIneligible = 12;
        else prepassSignature = masks | (static_cast<uint64_t>(compare) << 40U) | (1ULL << 63U);
    }
    // Prepass variants of the same program and vertex state: depth-only (no
    // colour or guide write) and the colour pass (compare EQUAL, no depth write).
    if (mNativePicaPrepassVariant == 1U || mNativePicaPrepassVariant == 3U) {
        for (auto& color : resolvedState.Colors) color.colorWriteMask = 0U;
    } else if (mNativePicaPrepassVariant == 2U) {
        resolvedState.DepthCompare = VK_COMPARE_OP_EQUAL;
        resolvedState.DepthWrite = false;
    }
    const auto sourceIdentity = [](const Extension::PicaAotShaderSourceIdentity& value) {
        return std::array<uint64_t, 3>{value.Id, value.SecondaryHash, value.Size};
    };
    static const bool emptyFragment = [] {
        const char* value = std::getenv("TRIAEVUM_DEPTH_PREPASS_EMPTY_FS");
        return value == nullptr || value[0] != '0';
    }();
    const bool emptyFragmentVariant = mNativePicaPrepassVariant == 1U && emptyFragment;
    Renderer3ds::PicaPipelineProgramIdentity programs{
        sourceIdentity(shader.VertexSource), sourceIdentity(shader.FragmentSource),
        sourceIdentity(shader.NriFragmentSource), shader.NriDescriptorContract};
    // The empty fragment stage is another program (and another pipeline).
    if (emptyFragmentVariant)
        programs = {sourceIdentity(shader.VertexSource), {0x656d707479667331ULL, 0U, 128U},
                    {0x656d707479667331ULL, 0U, 128U}, shader.NriDescriptorContract};
    // The program with the hands' depth per pixel is another one too
    if (draw.HandDepthPerPixel) programs.Fragment[2] |= 1ULL << 63U;
    // Built into a reused buffer and looked up by its bytes: only a new pipeline allocates its key
    static thread_local Renderer3ds::PicaPipelineIdentityBuffer key;
    Renderer3ds::BuildPicaPipelineIdentityInto(
        programs, draw, resolvedState, mPicaDynamicRenderingScope.Available(), key);
    auto found = mNativePicaPipelines.find(key.View());
    const bool inserted = found == mNativePicaPipelines.end();
    if (inserted)
        found = mNativePicaPipelines.try_emplace(std::vector<uint8_t>(key.View().begin(), key.View().end())).first;
    auto& record = found->second;
    if (inserted) {
        record.Id = {mNextPicaPipelineId++};
        record.PrepassSignature = prepassSignature;
        record.PrepassIneligible = prepassIneligible;
        // A kind of pipeline new to this session: its vertex program is one in use, and one no recipe
        // lists is learned. The prepass's variants are not what a recipe describes.
        if (recordInventory && mNativePicaPrepassVariant == 0U) NotePicaPipelineMade(describe());
    }
    // The eyes' atlas (its scope is the renderer's own, never NRI's): the draw takes the renderer's own
    // pipeline alone. Making the NRI one first as well would cost, on the Quest, a second 0.4 s of standing
    // picture for every material's first sight, for a pipeline only the game's own pass uses, which
    // makes it when it draws (TRIAEVUM_VR_EYE_PIPELINES_ONLY=0: both).
    static const bool eyePipelinesOnly = [] {
        const char* value = std::getenv("TRIAEVUM_VR_EYE_PIPELINES_ONLY");
        return value == nullptr || value[0] != '0';
    }();
    const bool eyesOnly = eyePipelinesOnly && mNativePicaPipelineEyesOnly &&
                          acquisition != NativePicaPipelineAcquisition::Libraries;
    // A record first made for the eyes has the renderer's own pipeline alone: a draw of it elsewhere (in an
    // NRI scope, which takes no Vulkan fallback) still needs NRI's - asked for, waited for or completed
    // below as for a new record, the renderer's own kept only if NRI's fails. Without it such a draw stops the
    // game ("NRI PICA draw ownership is unavailable in an NRI-owned rendering scope [owned_pipeline=0]"), as
    // when Ganondorf's arena turns to its cutscene.
    const bool nriWanted = !eyesOnly && !requireVulkan && shader.NriDescriptorContract &&
                           mNriPicaPipelineBridge.OwnedDrawsEnabled();
    if ((record.Vulkan != VK_NULL_HANDLE && !nriWanted) ||
        (!requireVulkan && mNriPicaPipelineBridge.OwnedPipelineReady(record.Id))) {
        return record;
    }
    if (!requireVulkan && record.NriPreparationAttempted) {
        // A creation of this record already started; Failed falls back below.
        const auto state = acquisition == NativePicaPipelineAcquisition::Background
            ? mNriPicaPipelineBridge.PollOwnedPipeline(record.Id)
            : mNriPicaPipelineBridge.CompleteOwnedPipeline(record.Id);
        if (state == Extension::NriPicaPipelineRequest::Ready) return record;
        if (state == Extension::NriPicaPipelineRequest::Pending) {
            if (pending != nullptr) *pending = true;
            return record;
        }
        if (acquisition == NativePicaPipelineAcquisition::Libraries) return record;
        if (record.Vulkan != VK_NULL_HANDLE) return record;   // NRI's failed: the renderer's own, made already
    }

    std::vector<VkVertexInputBindingDescription> bindings;
    bindings.reserve(draw.VertexBindings.size());
    for (const auto& binding : draw.VertexBindings) {
        if (binding.ByteStride == 0 || binding.Bytes.empty()) {
            throw std::runtime_error("native PICA vertex binding is empty");
        }
        bindings.push_back({binding.Binding, binding.ByteStride,
                            binding.PerInstance
                                ? VK_VERTEX_INPUT_RATE_INSTANCE
                                : VK_VERTEX_INPUT_RATE_VERTEX});
    }
    std::vector<VkVertexInputAttributeDescription> attributes;
    attributes.reserve(draw.VertexAttributes.size());
    bool nativeVertexFormatsSupported = true;
    for (const auto& attribute : draw.VertexAttributes) {
        const VkFormat format = ToNativeVkVertexFormat(
            attribute.Format, attribute.ComponentCount);
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(mPhysicalDevice, format,
                                            &properties);
        if ((properties.bufferFeatures &
             VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) == 0) {
            // The NRI path repacks such attributes into four floats (mobile
            // GPUs lack three-byte formats); only the legacy pipeline needs them.
            nativeVertexFormatsSupported = false;
        }
        attributes.push_back({attribute.Location, attribute.Binding, format,
                              attribute.ByteOffset});
    }
    std::vector<Extension::PicaNriSourceVertexBinding> nriSourceBindings;
    nriSourceBindings.reserve(draw.VertexBindings.size());
    for (const auto& binding : draw.VertexBindings) {
        nriSourceBindings.push_back(
            {binding.Binding, binding.ByteStride, binding.PerInstance});
    }
    std::vector<Extension::PicaNriSourceVertexAttribute> nriSourceAttributes;
    nriSourceAttributes.reserve(draw.VertexAttributes.size());
    for (const auto& attribute : draw.VertexAttributes) {
        nriSourceAttributes.push_back({
            attribute.Location, attribute.Binding,
            static_cast<Extension::PicaNriVertexScalar>(attribute.Format),
            attribute.ComponentCount, attribute.ByteOffset});
    }
    const auto nriVertexLayout = Extension::BuildPicaNriVertexInputLayout(
        nriSourceBindings, nriSourceAttributes);
    if (!nriVertexLayout.Valid())
        throw std::runtime_error(nriVertexLayout.Error);
    std::vector<VkVertexInputBindingDescription> nriBindings;
    nriBindings.reserve(nriVertexLayout.Bindings.size());
    for (const auto& binding : nriVertexLayout.Bindings) {
        nriBindings.push_back({
            binding.Binding, binding.ByteStride,
            binding.PerInstance ? VK_VERTEX_INPUT_RATE_INSTANCE
                                : VK_VERTEX_INPUT_RATE_VERTEX});
    }
    std::vector<VkVertexInputAttributeDescription> nriAttributes;
    nriAttributes.reserve(nriVertexLayout.Attributes.size());
    for (const auto& attribute : nriVertexLayout.Attributes) {
        nriAttributes.push_back({
            attribute.Location, attribute.Binding,
            VK_FORMAT_R32G32B32A32_SFLOAT, attribute.ByteOffset});
    }

    if (!eyesOnly && !record.NriPreparationAttempted && shader.NriDescriptorContract &&
        mNriPicaPipelineBridge.OwnedDrawsEnabled()) {
        record.NriPreparationAttempted = true;
        auto nriPipeline = resolvedState;
        nriPipeline.VertexSpirv = shader.NriVertexSpirv;
        nriPipeline.FragmentSpirv = shader.NriFragmentSpirv;
        // The prepass's depth-only variant writes no colour or guide: an empty
        // fragment stage, so no fragment is shaded. Same vertex SPIR-V and
        // vertex state (TRIAEVUM_DEPTH_PREPASS_EMPTY_FS=0 keeps the program).
        // OpCapability Shader; OpMemoryModel Logical GLSL450; OpEntryPoint
        // Fragment %1 "main"; OpExecutionMode %1 OriginUpperLeft; %2 void;
        // %3 fn(void); %1 = OpFunction; OpLabel; OpReturn; OpFunctionEnd.
        static constexpr uint32_t kEmptyFragmentSpirv[] = {
            0x07230203U, 0x00010000U, 0U, 5U, 0U,
            0x00020011U, 1U,
            0x0003000EU, 0U, 1U,
            0x0005000FU, 4U, 1U, 0x6E69616DU, 0U,
            0x00030010U, 1U, 7U,
            0x00020013U, 2U,
            0x00030021U, 3U, 2U,
            0x00050036U, 2U, 1U, 0U, 3U,
            0x000200F8U, 4U,
            0x000100FDU,
            0x00010038U,
        };
        if (emptyFragmentVariant) nriPipeline.FragmentSpirv = kEmptyFragmentSpirv;
        nriPipeline.VertexBindings = nriBindings;
        nriPipeline.VertexAttributes = nriAttributes;
        if (Renderer3ds::NriPicaPipelineTraceEnabled())
            std::fprintf(
                stderr,
                "TRIAEVUM_PICA_PIPELINE_REQUEST vs=%016llx fs=%016llx nri_source=%016llx domain=%u applied=%08x "
                "attachments=%02x recorded=%u acquisition=%u\n",
                static_cast<unsigned long long>(Renderer3ds::NriPicaTraceProgramHash(shader.NriVertexSpirv)),
                static_cast<unsigned long long>(Renderer3ds::NriPicaTraceProgramHash(shader.NriFragmentSpirv)),
                static_cast<unsigned long long>(shader.NriFragmentSource.Id), static_cast<unsigned>(domain),
                static_cast<unsigned>(appliedFeatures), static_cast<unsigned>(ActivePicaAttachmentRequirements().Key()),
                recordInventory ? 1U : 0U, static_cast<unsigned>(acquisition));
        if (acquisition == NativePicaPipelineAcquisition::Background && mPreparationQueue) {
            const auto state = mNriPicaPipelineBridge.RequestOwnedPipeline(
                record.Id, nriPipeline, Extension::NriPicaPipelineFactory::Default, *mPreparationQueue);
            if (state == Extension::NriPicaPipelineRequest::Pending) {
                if (pending != nullptr) *pending = true;
                return record;
            }
            if (state == Extension::NriPicaPipelineRequest::Failed)
                SPDLOG_WARN(
                    "NRI PICA pipeline creation failed for shader {}:{}",
                    draw.VertexShaderKey, draw.FragmentShaderKey);
        } else if (!mNriPicaPipelineBridge.CreateOwnedPipeline(
                       record.Id, nriPipeline,
                       acquisition == NativePicaPipelineAcquisition::Libraries
                           ? Extension::NriPicaPipelineFactory::Libraries
                           : Extension::NriPicaPipelineFactory::Default)) {
            SPDLOG_WARN(
                "NRI PICA pipeline creation failed for shader {}:{}",
                draw.VertexShaderKey, draw.FragmentShaderKey);
        }
    }
    if (!requireVulkan && mNriPicaPipelineBridge.OwnedPipelineReady(record.Id))
        return record;
    if (record.Vulkan != VK_NULL_HANDLE) return record;   // The renderer's own, made for the eyes already
    // An always-available program never takes the compiling Vulkan fallback.
    if (acquisition == NativePicaPipelineAcquisition::Libraries) return record;
    // The eyes' pipeline made aside (EyePipelinesInBackground), for a draw that can be left out meanwhile (one
    // asking with `pending`, in the background); a caller that cannot waits for a job already started
    const bool eyeJob = pending != nullptr && acquisition == NativePicaPipelineAcquisition::Background &&
                        EyePipelinesInBackground();
    bool eyeJobFailed = false;
    if (mEyePipelineJobs.contains(record.Id.Value)) {
        if (AwaitEyePipeline(record, eyeJob)) return record;
        if (mEyePipelineJobs.contains(record.Id.Value)) {
            *pending = true;   // eyeJob: a caller that waits unbounded has it Done
            mEyePipelinePending = true;
            return record;
        }
        eyeJobFailed = true;   // Made here, below
    }

    if (!nativeVertexFormatsSupported)
        throw std::runtime_error("native PICA vertex format is not supported by this GPU and the "
                                 "NRI pipeline is unavailable");
    EnsureNativePicaVulkanShaderModules(draw, shader);
    NativePicaVulkanPipelineParts parts;
    parts.Vertex = shader.VertexShader;
    parts.Fragment = draw.HandDepthPerPixel ? shader.HandDepthFragmentShader : shader.FragmentShader;
    parts.Bindings = bindings;
    parts.Attributes = attributes;
    parts.Topology = ToNativeVkTopology(draw.Topology);
    parts.State = &resolvedState;
    parts.Layout = mNativePicaPipelineLayout;
    parts.DepthFormat = mDepthFormat;
    parts.DynamicRendering = mPicaDynamicRenderingScope.Available();
    if (!parts.DynamicRendering)
        parts.RenderPass = ActivePicaAttachmentRequirements().NativeColorOnly() ? mNativePicaCanonicalRenderPass
                                                                               : mNativePicaRenderPass;
    if (eyeJob && !eyeJobFailed) {
        auto job = std::make_shared<EyePipelineJob>();
        job->Bindings = bindings;
        job->Attributes = attributes;
        job->State = resolvedState;
        job->Parts = parts;
        job->Parts.Bindings = job->Bindings;
        job->Parts.Attributes = job->Attributes;
        job->Parts.State = &job->State;
        job->Listed = !mPicaPipelineRecipeIds.empty() && !mPicaPipelinesNotListedIds.contains(PicaRecipeKind(describe()));
        job->Asked = std::chrono::steady_clock::now();
        StartEyePipelineWorker();
        {
            std::scoped_lock lock(mEyePipelineMutex);
            mEyePipelineQueue.push_back(job);
        }
        mEyePipelineWake.notify_one();
        mEyePipelineJobs.emplace(record.Id.Value, std::move(job));
        if (AwaitEyePipeline(record, true)) return record;
        if (mEyePipelineJobs.contains(record.Id.Value)) {
            *pending = true;
            mEyePipelinePending = true;
            return record;
        }
        // Its job failed: made here
    }
    VkPipeline pipeline = VK_NULL_HANDLE;
    // A device lost earlier surfaces here first: CheckVk prints the fault
    // report and breadcrumb trail before throwing.
    const auto pipelineStart = std::chrono::steady_clock::now();
    CheckVk(CreateNativePicaVulkanPipeline(mDevice, mPipelineCache, parts, &pipeline),
            "vkCreateGraphicsPipelines(native PICA)");
    // What a hitch in play is made of: any pipeline that took long to make says so
    const double pipelineMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pipelineStart).count();
    // With pipelines made ahead of play: whether the recipes listed this one - listed and still slow
    // means what was made ahead is not what the draw asked for; not listed, the recipes lack it
    if (pipelineMs > 15.0) {
        if (!mPicaPipelineRecipeIds.empty())
            SPDLOG_WARN("Slow pipeline (native PICA): {:.0f} ms ({} in the recipes{})", pipelineMs,
                        mPicaPipelinesNotListedIds.contains(PicaRecipeKind(describe())) ? "not listed" : "listed",
                        mPicaPipelineWarmRunning.load() ? "; they are still being made" : "");
        else
            SPDLOG_WARN("Slow pipeline (native PICA): {:.0f} ms", pipelineMs);
    }
    record.Vulkan = pipeline;
    ++mNativePicaVulkanPipelineCreations;
    // One the driver's cache already held takes about 1.5 ms on the Quest, a compiled one 0.4 s
    if (pipelineMs > 4.0) ++mNativePicaVulkanPipelineCompiles;
    return record;
}

void GfxRenderingAPIVulkan::PrewarmNativePicaPipelines() {
    if (!mPicaPipelinePrewarmEnabled ||
        !mPicaPipelineManifest.Loaded() ||
        !mPicaAotShaderPack.Loaded()) {
        return;
    }
    const uint8_t sampleCount =
        static_cast<uint8_t>(mNativePicaSampleCount);
    const auto activeFeatures = Extension::ResolvePicaShaderProfileFeatures(
        mFrameGraphicsSettings.Effects, mTemporalMotionEnabled,
        Extension::PicaExtensionPassEnabled(
            mPicaExtensionGraph,
            Extension::PicaExtensionPass::DirectionalShadowLighting));
    const uint64_t profile =
        static_cast<uint64_t>(ActivePicaAttachmentRequirements().Key()) |
        (static_cast<uint64_t>(sampleCount) << 8U) |
        (static_cast<uint64_t>(activeFeatures) << 16U) |
        (mNativeFidelityProfile ? 1ULL << 48U : 0U);
    if (!mPicaPipelinePrewarmedProfiles.insert(profile).second) {
        return;
    }
    mNativePicaPipelineEyesOnly = false;   // No draw's target here

    const std::array<uint8_t, 1> dummyVertexBytes{};
    for (const auto& entry : mPicaPipelineManifest.Entries()) {
        if (entry.AttachmentRequirementsKey !=
                ActivePicaAttachmentRequirements().Key() ||
            entry.SampleCount != sampleCount ||
            entry.DescriptorSchemaVersion !=
                mPicaAotShaderPack.DescriptorSchemaVersion() ||
            !entry.MatchesPrewarmProfile(
                activeFeatures, mNativeFidelityProfile)) {
            continue;
        }

        auto& shaderCache =
            entry.Domain == Extension::PicaGraphicsPipelineDomain::Canonical
                ? mCanonicalNativePicaShaders
                : mInstrumentedNativePicaShaders;
        const auto shaderKey = Renderer3ds::BuildPicaShaderModuleIdentity(
            {entry.VertexSource.Id, entry.VertexSource.SecondaryHash, entry.VertexSource.Size},
            {entry.FragmentSource.Id, entry.FragmentSource.SecondaryHash, entry.FragmentSource.Size},
            entry.DescriptorSchemaVersion, mNriPicaPipelineBridge.Available(), entry.ShaderOutputs);
        if (mNriPicaPipelineBridge.Available() &&
            !entry.NriFragmentAvailable) {
            ++mPicaPipelinePrewarmSkipped;
            continue;
        }
        auto shaderIt = shaderCache.find(shaderKey);
        if (shaderIt != shaderCache.end() &&
            (shaderIt->second.VertexSource != entry.VertexSource ||
             shaderIt->second.FragmentSource != entry.FragmentSource ||
             shaderIt->second.NriDescriptorContract !=
                 (entry.NriFragmentAvailable &&
                  mNriPicaPipelineBridge.Available()) ||
             (shaderIt->second.NriDescriptorContract &&
              shaderIt->second.NriFragmentSource !=
                  entry.NriFragmentSource) ||
             shaderIt->second.FragmentOutputs != entry.ShaderOutputs)) {
            ++mPicaPipelinePrewarmSkipped;
            continue;
        }
        if (shaderIt == shaderCache.end()) {
            const auto vertexSpirv = mPicaAotShaderPack.Find(
                Extension::PicaAotShaderStage::Vertex, entry.VertexSource);
            const auto fragmentSpirv = mPicaAotShaderPack.Find(
                Extension::PicaAotShaderStage::Fragment,
                entry.FragmentSource);
            if (vertexSpirv.empty() || fragmentSpirv.empty()) {
                ++mPicaPipelinePrewarmSkipped;
                continue;
            }
            std::span<const uint32_t> nriFragmentSpirv;
            if (entry.NriFragmentAvailable &&
                mNriPicaPipelineBridge.Available()) {
                nriFragmentSpirv = mPicaAotShaderPack.Find(
                    Extension::PicaAotShaderStage::NriFragment,
                    entry.NriFragmentSource);
                if (nriFragmentSpirv.empty()) {
                    ++mPicaPipelinePrewarmSkipped;
                    continue;
                }
            }

            NativePicaShaderProgram shader;
            shader.VertexSource = entry.VertexSource;
            shader.FragmentSource = entry.FragmentSource;
            shader.NriFragmentSource = entry.NriFragmentSource;
            shader.FragmentOutputs = entry.ShaderOutputs;
            try {
                shader.NriVertexSpirv.assign(vertexSpirv.begin(),
                                             vertexSpirv.end());
                shader.VertexShader =
                    CreateShaderModuleFromSpirv(vertexSpirv);
                shader.FragmentShader =
                    CreateShaderModuleFromSpirv(EyeFragmentSpirv(fragmentSpirv));
                ++mNativePicaVulkanShaderPairCreations;
                if (!nriFragmentSpirv.empty()) {
                    shader.NriFragmentSpirv.assign(
                        nriFragmentSpirv.begin(), nriFragmentSpirv.end());
                    shader.NriDescriptorContract = true;
                }
                shaderIt = shaderCache.emplace(shaderKey,
                                               std::move(shader)).first;
            } catch (const std::exception& exception) {
                if (shader.FragmentShader != VK_NULL_HANDLE) {
                    vkDestroyShaderModule(mDevice, shader.FragmentShader,
                                          nullptr);
                }
                if (shader.VertexShader != VK_NULL_HANDLE) {
                    vkDestroyShaderModule(mDevice, shader.VertexShader,
                                          nullptr);
                }
                ++mPicaPipelinePrewarmSkipped;
                SPDLOG_WARN(
                    "Native PICA pipeline prewarm shader creation failed: {}",
                    exception.what());
                continue;
            }
        }

        std::vector<GfxNativePicaVertexBindingView> bindings;
        bindings.reserve(entry.VertexBindings.size());
        for (const auto& source : entry.VertexBindings) {
            bindings.push_back({
                source.Binding, source.ByteStride, source.PerInstance,
                dummyVertexBytes});
        }
        std::vector<GfxNativePicaVertexAttributeView> attributes;
        attributes.reserve(entry.VertexAttributes.size());
        for (const auto& source : entry.VertexAttributes) {
            attributes.push_back({
                source.Location, source.Binding, source.Format,
                source.ComponentCount, source.ByteOffset});
        }
        GfxNativePicaDrawView draw;
        draw.CanonicalDescriptorSchemaVersion =
            entry.DescriptorSchemaVersion;
        if (!entry.CanonicalPipelineIds.empty()) {
            draw.CanonicalPipelineId =
                *entry.CanonicalPipelineIds.begin();
        }
        draw.VertexShaderKey = entry.VertexShaderKey;
        draw.FragmentShaderKey = entry.FragmentShaderKey;
        draw.VertexBindings = bindings;
        draw.VertexAttributes = attributes;
        draw.Topology = entry.Topology;
        draw.CullMode = entry.CullMode;
        draw.FramebufferFlipped = entry.FramebufferFlipped;
        draw.ColorWriteMask = entry.ColorWriteMask;
        draw.FragmentOperationMode = entry.FragmentOperationMode;
        draw.LogicOperation = entry.LogicOperation;
        draw.Blend.Enabled = entry.Blend.Enabled;
        draw.Blend.EquationRgb = entry.Blend.EquationRgb;
        draw.Blend.EquationAlpha = entry.Blend.EquationAlpha;
        draw.Blend.SourceRgb = entry.Blend.SourceRgb;
        draw.Blend.DestRgb = entry.Blend.DestRgb;
        draw.Blend.SourceAlpha = entry.Blend.SourceAlpha;
        draw.Blend.DestAlpha = entry.Blend.DestAlpha;
        draw.AlphaTestEnabled = entry.AlphaTestEnabled;
        draw.DepthTestEnabled = entry.DepthTestEnabled;
        draw.DepthWriteEnabled = entry.DepthWriteEnabled;
        draw.DepthCompare = entry.DepthCompare;
        draw.Stencil.Enabled = entry.Stencil.Enabled;
        draw.Stencil.Compare = entry.Stencil.Compare;
        draw.Stencil.Reference = entry.Stencil.Reference;
        draw.Stencil.CompareMask = entry.Stencil.CompareMask;
        draw.Stencil.WriteMask = entry.Stencil.WriteMask;
        draw.Stencil.Fail = entry.Stencil.Fail;
        draw.Stencil.DepthFail = entry.Stencil.DepthFail;
        draw.Stencil.Pass = entry.Stencil.Pass;

        const size_t pipelineCount = mNativePicaPipelines.size();
        try {
            GetOrCreateNativePicaPipeline(
                draw, shaderIt->second, entry.WritesReactiveMask,
                entry.Domain ==
                        Extension::PicaGraphicsPipelineDomain::Canonical
                    ? Extension::PicaShaderDomain::Canonical
                    : Extension::PicaShaderDomain::Instrumented,
                entry.RequestedFeatures, entry.AppliedFeatures,
                false, entry.OutlineOcclusionOnly);
            if (mNativePicaPipelines.size() == pipelineCount) {
                ++mPicaPipelinePrewarmReused;
            } else {
                ++mPicaPipelinePrewarmCreated;
            }
        } catch (const std::exception& exception) {
            ++mPicaPipelinePrewarmSkipped;
            SPDLOG_WARN("Native PICA pipeline prewarm failed: {}",
                        exception.what());
        }
    }
}

// Pipelines made ahead of play (VR). On the Quest every pipeline the driver has not compiled before
// stops the render thread for about 0.4 s when its first draw comes - twice, for the game's own pass
// (NRI) and for the eyes' (the renderer's own): a freeze in play each time.
// The game ships the recipes of its pipelines (the installer's shader corpus,
// --pica-pipeline-manifest) and their programs (--pica-aot-shader-pack), which the PC's installer
// compiles before the first start; a headset has no installer. So a thread of its own makes them all
// here, at low priority while the title and the game run, into the two driver caches - the same way
// the installer does (ResolvePicaPipelinePreparationItem, PreparePipeline), and the eyes' twin by the
// function the draw itself uses. Nothing made here is kept or drawn with: the draw still makes its own
// pipeline, which the driver's cache then serves in a millisecond or two. With a warm cache the whole
// list takes a second or two; after an install or a driver update, some minutes.
// TRIAEVUM_PIPELINE_WARM=0 off, =1 also outside VR. With foveation too: the eyes' programs get their
// shading-rate change in the compiled module here as in the draw (EyeFragmentSpirv), the recipes' sources
// are the ones drawn.
void GfxRenderingAPIVulkan::StartPicaPipelineWarm() {
    if (mPicaPipelineWarmStarted) return;
    mPicaPipelineWarmStarted = true;
    const char* choice = std::getenv("TRIAEVUM_PIPELINE_WARM");
    const bool vr = Vr::Requested();
    if (!(choice != nullptr && choice[0] != '\0' ? choice[0] == '1' : vr)) return;
    const char* missing = !mPicaAotShaderPack.Loaded() ? "no shader pack (--pica-aot-shader-pack)"
        : mPicaPipelineRecipes.empty() ? "no pipeline recipes (--pica-pipeline-manifest, or pipelines-*.json beside the pack)"
        : !mNriPicaPipelineBridge.Available() ? "the NRI pipeline bridge is not available"
        : nullptr;
    if (missing != nullptr) {
        SPDLOG_WARN("Pipelines ahead of play: off - {}", missing);
        return;
    }
    const uint8_t frameKey = mFramePicaAttachmentRequirements.Key();
    const uint8_t samples = static_cast<uint8_t>(mNativePicaSampleCount);
    mPicaPipelineWarmSamples.store(samples);
    std::vector<Extension::PicaGraphicsPipelineManifestEntry> entries;
    // This installation's learned ones are first in the list (LoadPicaPipelineRecipes). Each is made at this
    // session's sample count, whatever count it was recorded at: the shipped lists are all without MSAA, and
    // with only the recipes of its own count, a session with MSAA would have almost none made ahead (the kinds
    // are one recipe whatever their count: PicaRecipeKind)
    for (const auto& entry : mPicaPipelineRecipes)
        if (entry.Valid() && entry.NriFragmentAvailable &&
            entry.DescriptorSchemaVersion == mPicaAotShaderPack.DescriptorSchemaVersion() &&
            (entry.AttachmentRequirementsKey == 0U || entry.AttachmentRequirementsKey == frameKey)) {
            entries.push_back(entry);
            entries.back().SampleCount = samples;
        }
    if (entries.empty()) {
        SPDLOG_WARN("Pipelines ahead of play: none of the {} recipes fits this session", mPicaPipelineRecipes.size());
        return;
    }
    SPDLOG_WARN("Pipelines ahead of play: {} of the {} recipes fit this session's settings{}", entries.size(),
                mPicaPipelineRecipes.size(), vr ? " - each for the eyes, then for the game's own pass" : "");
    mPicaPipelineWarmStop.store(false);
    mPicaPipelineWarmRunning.store(true);
    mPicaPipelineWarmThreadStarted.store(true);
    mPicaPipelineWarmThread = std::thread([this, entries = std::move(entries), vr]() mutable {
        RunPicaPipelineWarm(std::move(entries), vr);
        mPicaPipelineWarmRunning.store(false);
    });
}

void GfxRenderingAPIVulkan::StopPicaPipelineWarm() {
    mPicaPipelineWarmStop.store(true);
    if (mPicaPipelineWarmThread.joinable()) mPicaPipelineWarmThread.join();
    mPicaPipelineWarmRunning.store(false);
}

void GfxRenderingAPIVulkan::RunPicaPipelineWarm(
    std::vector<Extension::PicaGraphicsPipelineManifestEntry> entries, bool eyes) {
    // Below the game's, the renderer's and the headset's threads
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#else
    setpriority(PRIO_PROCESS, 0, 10);   // Linux, Android: the calling thread
#endif
    using Clock = std::chrono::steady_clock;
    const auto milliseconds = [](Clock::time_point since) {
        return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
    };
    const auto module = [this](std::span<const uint32_t> spirv) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = spirv.size_bytes();
        info.pCode = spirv.data();
        VkShaderModule made = VK_NULL_HANDLE;
        return vkCreateShaderModule(mDevice, &info, nullptr, &made) == VK_SUCCESS ? made : VkShaderModule{VK_NULL_HANDLE};
    };
    // The renderer's own cache to the disk, not while the frame's end writes it
    const auto store = [this] {
        while (mNativePipelineCacheStoring.exchange(true)) {
            if (mPicaPipelineWarmStop.load()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        StoreNativePipelineCache();
        mNativePipelineCacheStoring.store(false);
    };
    const auto started = Clock::now();
    auto stored = started, told = started;
    size_t game = 0, eye = 0, handDepths = 0, compiled = 0, compiledAtStore = 0, leftOut = 0, notForEyes = 0;
    double gameMs = 0.0, eyeMs = 0.0;
    // One recipe's pipeline for the game's own pass (NRI's cache), as the installer makes it
    const auto makeGame = [&](const Extension::PicaGraphicsPipelineManifestEntry& entry) {
        try {
            const auto item = Extension::ResolvePicaPipelinePreparationItem(
                entry, mPicaAotShaderPack, mDepthFormat, &Extension::FindPicaBuiltInFragmentSpirv);
            const auto since = Clock::now();
            if (mNriPicaPipelineBridge.PreparePipeline(item.Descriptor)) {
                const double ms = milliseconds(since);
                ++game, gameMs += ms, compiled += ms > 4.0 ? 1U : 0U;
            } else {
                ++leftOut;
            }
        } catch (const std::exception&) {
            ++leftOut;   // A recipe whose program the pack does not carry
        }
    };
    // And its twin for the eyes (the renderer's own cache): the combined-sampler fragment program, found
    // as the draw finds it (ResolveNativePicaShaderSpirv), and the draw's own vertex formats
    const auto makeEyeForm = [&](const Extension::PicaGraphicsPipelineManifestEntry& entry, bool handDepth) {
        try {
            const auto item = Extension::ResolvePicaPipelinePreparationItem(
                entry, mPicaAotShaderPack, mDepthFormat, &Extension::FindPicaBuiltInFragmentSpirv);
            const auto& source = entry.FragmentSource;
            std::span<const uint32_t> fragment =
                Extension::FindPicaBuiltInFragmentSpirv({source.Id, source.SecondaryHash, source.Size}, false);
            if (fragment.empty()) fragment = mPicaAotShaderPack.Find(Extension::PicaAotShaderStage::Fragment, source);
            // Recorded with shadow maps that only the game's own pass binds (point lights', contact): the eyes never
            // draw with it, and their layout has no such binding, which crashes some drivers
            if (!fragment.empty() && !Renderer3ds::PicaSpirvBindingsWithin(fragment, mNativePicaLayoutBindings)) {
                ++notForEyes;
                return;
            }
            std::vector<VkVertexInputBindingDescription> bindings;
            for (const auto& binding : entry.VertexBindings)
                bindings.push_back({binding.Binding, binding.ByteStride,
                                    binding.PerInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
            std::vector<VkVertexInputAttributeDescription> attributes;
            bool supported = !fragment.empty();
            for (const auto& attribute : entry.VertexAttributes) {
                const VkFormat format = ToNativeVkVertexFormat(attribute.Format, attribute.ComponentCount);
                VkFormatProperties properties{};
                vkGetPhysicalDeviceFormatProperties(mPhysicalDevice, format, &properties);
                supported = supported && (properties.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) != 0;
                attributes.push_back({attribute.Location, attribute.Binding, format, attribute.ByteOffset});
            }
            if (!supported) {
                ++leftOut;
                return;
            }
            NativePicaVulkanPipelineParts parts;
            parts.Vertex = module(item.Descriptor.VertexSpirv);
            const auto eyeFragment = handDepth ? EyeFragmentSpirv(Renderer3ds::WritePicaSpirvHandDepth(fragment))
                                               : EyeFragmentSpirv(fragment);
            parts.Fragment = module(eyeFragment);
            parts.Bindings = bindings;
            parts.Attributes = attributes;
            parts.Topology = ToNativeVkTopology(entry.Topology);
            parts.State = &item.Descriptor;
            parts.Layout = mNativePicaPipelineLayout;
            parts.DepthFormat = mDepthFormat;
            parts.DynamicRendering = mPicaDynamicRenderingScope.Available();
            // Render passes are remade when MSAA changes: held while one is used, and none of an old count
            std::unique_lock passes(mPicaPipelineWarmPassMutex, std::defer_lock);
            bool stale = false;
            if (!parts.DynamicRendering) {
                passes.lock();
                stale = mPicaPipelineWarmSamples.load() != entry.SampleCount;
                parts.RenderPass = entry.AttachmentRequirementsKey == 0U ? mNativePicaCanonicalRenderPass : mNativePicaRenderPass;
            }
            VkPipeline pipeline = VK_NULL_HANDLE;
            const auto since = Clock::now();
            const VkResult result = !stale && parts.Vertex != VK_NULL_HANDLE && parts.Fragment != VK_NULL_HANDLE
                ? CreateNativePicaVulkanPipeline(mDevice, mPipelineCache, parts, &pipeline) : VK_ERROR_UNKNOWN;
            if (passes.owns_lock()) passes.unlock();
            const double ms = milliseconds(since);
            if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(mDevice, pipeline, nullptr);
            if (parts.Fragment != VK_NULL_HANDLE) vkDestroyShaderModule(mDevice, parts.Fragment, nullptr);
            if (parts.Vertex != VK_NULL_HANDLE) vkDestroyShaderModule(mDevice, parts.Vertex, nullptr);
            if (result == VK_ERROR_DEVICE_LOST) {
                mPicaPipelineWarmStop.store(true);
                return;
            }
            if (result == VK_SUCCESS) ++eye, handDepths += handDepth ? 1U : 0U, eyeMs += ms, compiled += ms > 4.0 ? 1U : 0U;
            else ++leftOut;
        } catch (const std::exception&) {
            ++leftOut;
        }
    };
    // What the hands' vertex program draws is also drawn with its depth per pixel, when Link's body or arms are shown;
    // his tunic then with the game's culling, which a mirrored world or the other hand turns round
    const auto makeEye = [&](const Extension::PicaGraphicsPipelineManifestEntry& entry) {
        makeEyeForm(entry, false);
        if (!Renderer3ds::IsPicaHandVertexSpirv(mPicaAotShaderPack.Find(Extension::PicaAotShaderStage::Vertex, entry.VertexSource)))
            return;
        for (const auto cull : {::Oot3d::Renderer::NativeCullMode::KeepAll, ::Oot3d::Renderer::NativeCullMode::KeepCounterClockwise,
                                ::Oot3d::Renderer::NativeCullMode::KeepClockwise}) {
            auto form = entry;
            form.CullMode = cull;
            makeEyeForm(form, true);
        }
    };
    // The recipes are of every setting the lists were recorded with; a session draws with the vertex
    // programs of its own (two of the six the shipped lists know). Only those recipes are made - the eyes'
    // first, which play waits for, then the game's own pass - and the rest as soon as a draw uses their
    // vertex program (watched for until the game ends: a second program may come minutes in).
    enum : uint8_t { kEyeDone = 1U, kGameDone = 2U };
    std::vector<uint8_t> state(entries.size(), eyes ? uint8_t{0U} : uint8_t{kEyeDone});
    const auto inUse = [this](uint64_t vertexProgram) {
        // Drawn with this session, or in an earlier one - or a first start, with no record yet: every recipe, so
        // that all of it is made under the preparation screen and none in play
        std::scoped_lock lock(mPicaVertexProgramsMutex);
        return !mPicaVertexProgramsKnownLoaded || mPicaVertexProgramsSeen.contains(vertexProgram) ||
               mPicaVertexProgramsKnown.contains(vertexProgram);
    };
    const auto afterEach = [&](size_t done, size_t of, const char* what) {
        // What the driver compiled must outlive a headset's session, which is killed, not quit - and one left under
        // the shader screen within its first minute, so that the next start goes on from there
        if (compiled != compiledAtStore && Clock::now() - stored > std::chrono::seconds(20)) {
            store();
            stored = Clock::now(), compiledAtStore = compiled;
        }
        if (Clock::now() - told > std::chrono::seconds(20)) {
            told = Clock::now();
            SPDLOG_WARN("Pipelines ahead of play: {} of {} {} so far ({} compiled by the driver, the rest from its cache)",
                        done, of, what, compiled);
        }
        mPicaPipelineWarmBatchDone.fetch_add(1U);
        mPicaPipelineWarmCompiled.store(compiled);
        // The game's own threads first
        std::this_thread::yield();
    };
    bool summed = false, firstStartNoted = false;
    uint32_t madeAt = entries.empty() ? 1U : entries.front().SampleCount;
    const auto samplesChanged = [&] { return mPicaPipelineWarmSamples.load() != madeAt; };
    while (!mPicaPipelineWarmStop.load()) {
        // MSAA changed in play: every recipe again at the new count (the eyes no longer draw with the old one's)
        if (samplesChanged()) {
            madeAt = mPicaPipelineWarmSamples.load();
            for (auto& entry : entries) entry.SampleCount = static_cast<uint8_t>(madeAt);
            std::fill(state.begin(), state.end(), eyes ? uint8_t{0U} : uint8_t{kEyeDone});
            summed = false;
            SPDLOG_WARN("Pipelines ahead of play: the eyes draw with {} sample{} now - the recipes made again at that count",
                        madeAt, madeAt == 1U ? "" : "s");
        }
        std::vector<size_t> due;
        for (size_t index = 0; index < entries.size(); ++index)
            if (state[index] != (kEyeDone | kGameDone) && inUse(entries[index].VertexShaderKey)) due.push_back(index);
        if (due.empty()) {
            // Nothing to make: all done, or no draw has used the others' vertex programs (yet)
            if (!summed && (eye != 0U || game != 0U)) {
                summed = true;
                size_t waiting = 0U;
                for (const auto value : state) waiting += value != (kEyeDone | kGameDone) ? 1U : 0U;
                if (compiled != compiledAtStore) store(), stored = Clock::now(), compiledAtStore = compiled;
                {
                    // A first start's whole list made: from the next start, only the programs it has drawn with
                    std::scoped_lock lock(mPicaVertexProgramsMutex);
                    if (!mPicaVertexProgramsKnownLoaded && waiting == 0U && !mPicaVertexProgramsPath.empty() && !firstStartNoted) {
                        firstStartNoted = true;
                        if (std::FILE* file = std::fopen(mPicaVertexProgramsPath.string().c_str(), "a"); file != nullptr) {
                            std::fputs("done\n", file);
                            std::fclose(file);
                        }
                    }
                }
                SPDLOG_WARN("Pipelines ahead of play: done in {:.1f} s at {} sample{} - {} for the eyes ({:.0f} ms; {} of them with the "
                            "hands' depth per pixel), {} for the game's own "
                            "pass ({:.0f} ms); {} compiled by the driver, the rest from its cache; {} left out, {} not for the eyes; {} recipes "
                            "are of vertex programs this session has not used",
                            milliseconds(started) / 1000.0, madeAt, madeAt == 1U ? "" : "s", eye, eyeMs, handDepths, game, gameMs, compiled,
                            leftOut, notForEyes, waiting);
                if (Renderer3ds::PicaVrs::Foveation())
                    SPDLOG_WARN("Foveation: {} of {} eye fragment programs so far have derivatives, taken per pixel",
                                gEyeFragmentsChanged.load(), gEyeFragmentsAsked.load());
            }
            mPicaPipelineWarmRunning.store(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }
        // The preparation screen's bar: this batch, each recipe for the eyes and for the game's own pass
        mPicaPipelineWarmBatchDone.store(0U);
        mPicaPipelineWarmBatch.store(due.size() * 2U);
        mPicaPipelineWarmRunning.store(true);
        summed = false;
        size_t done = 0U;
        for (const size_t index : due) {
            if (mPicaPipelineWarmStop.load() || samplesChanged()) break;
            if ((state[index] & kEyeDone) == 0U) {
                makeEye(entries[index]);
                state[index] |= kEyeDone;
            }
            afterEach(++done, due.size(), "eye pipelines");
        }
        done = 0U;
        for (const size_t index : due) {
            if (mPicaPipelineWarmStop.load() || samplesChanged()) break;
            makeGame(entries[index]);
            state[index] |= kGameDone;
            afterEach(++done, due.size(), "pipelines of the game's own pass");
        }
    }
    // Stopped with compiled ones not yet on the disk: shutdown writes the cache itself
}

} // namespace Fast

#endif
