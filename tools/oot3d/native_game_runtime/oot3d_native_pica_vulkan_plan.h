#pragma once

#include "oot3d_native_pica_fragment_shader_gen.h"
#include "oot3d_native_pica_program_descriptor.h"
#include "oot3d_native_pica_shader_gen.h"
#include "oot3d_native_pica_submission.h"
#include "fast/vr/vr_head.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Fast::Vr { struct MarketClusters; }
namespace Oot3dVrArms { struct Maps; }

namespace Oot3dNativeGame {

struct StaticShadowActorPolicy;

enum class Oot3dPicaVertexInputRate : uint8_t {
    PerVertex,
    PerInstance,
};

struct Oot3dPicaVulkanVertexBinding {
    uint8_t Binding = 0;
    uint16_t ByteStride = 0;
    Oot3dPicaVertexInputRate InputRate =
        Oot3dPicaVertexInputRate::PerVertex;
    std::vector<uint8_t> Bytes;
    std::shared_ptr<const std::vector<uint8_t>> SharedBytes;
    uint32_t SourcePhysicalAddress = 0;
    uint64_t ContentVersion = 0;
    bool ContentVersionAvailable = false;

    [[nodiscard]] std::span<const uint8_t> ResolvedBytes() const {
      return SharedBytes != nullptr ? std::span<const uint8_t>(*SharedBytes)
                                    : std::span<const uint8_t>(Bytes);
    }

    std::vector<uint8_t> &MutableBytes() {
      if (SharedBytes != nullptr) {
        Bytes.assign(SharedBytes->begin(), SharedBytes->end());
        SharedBytes.reset();
      }
      ContentVersion = 0;
      ContentVersionAvailable = false;
      return Bytes;
    }
};

struct Oot3dPicaVulkanVertexAttribute {
    uint8_t Location = 0;
    uint8_t Binding = 0;
    Oot3dPicaVertexFormat Format = Oot3dPicaVertexFormat::Float;
    uint8_t ComponentCount = 4;
    uint16_t ByteOffset = 0;
};

struct Oot3dPicaVulkanTextureBinding {
    uint8_t Slot = 0;
    Oot3dPicaTextureState State;
    std::vector<uint8_t> NativeBytes;
    std::shared_ptr<const std::vector<uint8_t>> SharedNativeBytes;
    uint64_t NativeContentHash = 0;
    bool NativeContentHashAvailable = false;
    uint64_t NativeBaseLevelContentHash = 0;
    bool NativeBaseLevelContentHashAvailable = false;
    // Explicit producers of this binding's bytes, carried from the immutable
    // draw snapshot. Empty for an ordinary CPU-owned texture; never derived
    // from a hash or from an absent hash.
    std::vector<Fast::Renderer3ds::PicaTextureCopyReference> CopyReferences;

    [[nodiscard]] std::span<const uint8_t> ResolvedNativeBytes() const {
        return SharedNativeBytes != nullptr
                   ? std::span<const uint8_t>(*SharedNativeBytes)
                   : std::span<const uint8_t>(NativeBytes);
    }
};

bool ResolveOot3dPicaTextureContentIdentity(
    Oot3dPicaVulkanTextureBinding& texture, std::string* error = nullptr);

// What a plan keeps of its parametric (uber) program: the key, identity and
// hooks; the source is SharedUberFragmentShaderSource. A whole
// Oot3dPicaGeneratedFragmentShader here carried a 6 KB uniform state nobody
// read, copied with every move of every plan.
struct Oot3dPicaPlanUberFragmentShader {
    uint64_t StateKey = 0;
    Oot3d::Renderer::PicaShaderSourceIdentity SourceIdentity;
    Oot3d::Renderer::PicaShaderHookLayout Hooks;
};

struct Oot3dPicaVulkanDrawPlan {
    uint64_t SubmissionId = 0;
    uint32_t CommandListAddress = 0;
    uint32_t CommandListOffsetWords = 0;
    Oot3dPicaCompositionDomain CompositionDomain =
        Oot3dPicaCompositionDomain::Unknown;
    Oot3dPicaCompositionAttribution Composition;
    Fast::Renderer3ds::PicaNativeLightBinding LightBinding;
    Oot3dPicaCanonicalDrawIdentity CanonicalIdentity;
    Oot3dPicaFragmentFeatureSet FragmentFeatures;
    Oot3dPicaGeneratedVertexShader VertexShader;
    Oot3dPicaGeneratedFragmentShader FragmentShader;
    // The title's interface frame along native Y relative to the screen
    // (Oot3d::Renderer::ResolvePicaRasterCanvas); 1 = the screen itself.
    float UiFrameExtensionY = 1.0F;
    std::shared_ptr<const std::string> SharedVertexShaderSource;
    std::shared_ptr<const std::string> SharedFragmentShaderSource;
    // The parametric program of the same draw (hybrid preparation); no source
    // when the draw has none or the specialized program is already parametric.
    Oot3dPicaPlanUberFragmentShader UberFragmentShader;
    std::shared_ptr<const std::string> SharedUberFragmentShaderSource;
    Oot3dPicaDecodedDrawState State;
    std::vector<Oot3dPicaVulkanVertexBinding> VertexBindings;
    std::vector<Oot3dPicaVulkanVertexAttribute> VertexAttributes;
    std::vector<uint8_t> IndexBytes;
    std::shared_ptr<const std::vector<uint8_t>> SharedIndexBytes;
    uint32_t IndexPhysicalAddress = 0;
    uint64_t IndexContentVersion = 0;
    bool IndexContentVersionAvailable = false;
    bool Indexed = false;
    bool IndicesAre16Bit = false;
    int32_t BaseVertex = 0;
    uint32_t VertexCount = 0;
    std::vector<Oot3dPicaVulkanTextureBinding> Textures;
    std::shared_ptr<const Oot3dPicaLightingLutState> LightingLuts;
    uint64_t GeometryIdentity = 0;
    uint64_t GeometryContentVersion = 0;
    bool GeometryIdentityAvailable = false;
    // VR first person's late hands (fast/vr/vr_head.h): on the draws of Link's hands, the last frames' records
    // of them as captured, and (MarkVrHandDraws, as the frame closes) the bone-palette matrices each hand
    // moves - bit k the palette's k-th matrix; 0 his left-hand bone's, 1 his right's
    std::shared_ptr<const Fast::Vr::DrawnHandFrames> VrHands;
    uint16_t VrHandSlots[2] = {0U, 0U};
    // First person's arms (oot3d_vr_arms.h), marked with the hands: a draw of his body's mesh with arms in it (an index in
    // kParts), the matrices of a hand's draw that stand for its forearm, by hand (WornOnForearm: that bone's own matrix),
    // and where the frame has him
    int8_t VrArmPart = -1;
    int8_t VrArmAlone = -1;   // Such a draw for this arm by itself, his body not shown; -1: as his body has it
    bool VrWornOnForearm = false;
    uint16_t VrForearmSlots[2] = {0U, 0U};
    std::shared_ptr<const Oot3dVrArms::Maps> VrArms;
    // An actor's draw that goes with a hand (an arrow on the string, a hook): the motion it takes
    // (Fast::Vr::RenderHandMotion's side), -1 none
    int8_t VrHandMotion = -1;
    // VR: every triangle of the draw folded away (an area edited in Blender: its own draws are in the edit, their
    // pieces are draws of their own after them). The eyes leave it out.
    bool VrNothingDrawn = false;
    // VR: the box the draw's positions lie in, as its vertex program reads them (before its model rows), when the
    // town code knows it (its pieces). The eyes leave out a draw whose box is wholly outside their view.
    bool VrBoundsAvailable = false;
    std::shared_ptr<const Fast::Vr::MarketClusters> VrMarket;   // Static Market pieces, before any camera-dependent filtering
    float VrBoundsMin[3] = {0.0F, 0.0F, 0.0F};
    float VrBoundsMax[3] = {0.0F, 0.0F, 0.0F};
    // VR: drawn in the Market joined with the Temple of Time's courtyard (oot3d_vr_court_wall.h): bit k for its wall k
    // checked whole in this scene - the eyes also leave the draw out when it lies wholly behind one of them from each eye
    uint8_t VrCourtWalls = 0U;
    // VR: a solid piece the host added in place of the game's cut-out picture of it: its alpha test discards none of it
    bool VrSolid = false;

    [[nodiscard]]

    std::span<const uint8_t> ResolvedIndexBytes() const {
      return SharedIndexBytes != nullptr
                 ? std::span<const uint8_t>(*SharedIndexBytes)
                 : std::span<const uint8_t>(IndexBytes);
    }

    std::string_view ResolvedVertexShaderSource() const {
      return SharedVertexShaderSource != nullptr
                 ? std::string_view(*SharedVertexShaderSource)
                 : std::string_view(VertexShader.Source);
    }

    std::string_view ResolvedFragmentShaderSource() const {
        return SharedFragmentShaderSource != nullptr
                   ? std::string_view(*SharedFragmentShaderSource)
                   : std::string_view(FragmentShader.Source);
    }
};

struct Oot3dPicaVulkanDrawOverrides {
    const Oot3dPicaVertexUniformState* VertexUniforms = nullptr;
    const Oot3dPicaFragmentUniformState* FragmentUniforms = nullptr;
    const Fast::Renderer3ds::PicaNativeLightBinding* LightBinding = nullptr;
    const Oot3dPicaViewportState* Viewport = nullptr;
    const std::array<float, 4>* BlendConstantColor = nullptr;
    const std::vector<Oot3dPicaVulkanVertexBinding>* VertexBindings = nullptr;
    const Oot3dVrArms::Maps* VrArms = nullptr;   // The plan's VrArms as this picture has them
    // The drawing title's static shadow actor policy; null keeps OoT3D's
    // (the single-title paths that never install one).
    const StaticShadowActorPolicy* StaticShadowActors = nullptr;
};

struct Oot3dPicaVulkanCachedShaderSource {
    std::shared_ptr<const std::string> Source;
    Oot3d::Renderer::PicaShaderSourceIdentity Identity;
};

struct Oot3dPicaVulkanVertexStructuralStateKey {
    uint64_t VertexProgramMutationIdentity = 0;
    uint64_t VertexSwizzleMutationIdentity = 0;
    uint64_t GeometryProgramMutationIdentity = 0;
    uint64_t GeometrySwizzleMutationIdentity = 0;
    size_t VertexProgramWordCount = 0;
    size_t VertexSwizzleWordCount = 0;
    size_t GeometryProgramWordCount = 0;
    size_t GeometrySwizzleWordCount = 0;
    // 0x04f..0x056 plus shader-mode/input-map registers 0x229,
    // 0x2b9, 0x2ba and 0x2bd. These are the complete non-bytecode inputs
    // used by the canonical vertex-program identity.
    std::array<uint32_t, 12> InterfaceWords{};
    bool operator==(
        const Oot3dPicaVulkanVertexStructuralStateKey&) const = default;
};

struct Oot3dPicaVulkanVertexStructuralStateKeyHash {
    size_t operator()(
        const Oot3dPicaVulkanVertexStructuralStateKey& key) const noexcept {
        size_t hash = 1469598103934665603ULL;
        const auto append = [&](uint64_t value) {
            hash ^= static_cast<size_t>(value);
            hash *= static_cast<size_t>(1099511628211ULL);
        };
        append(key.VertexProgramMutationIdentity);
        append(key.VertexSwizzleMutationIdentity);
        append(key.GeometryProgramMutationIdentity);
        append(key.GeometrySwizzleMutationIdentity);
        append(key.VertexProgramWordCount);
        append(key.VertexSwizzleWordCount);
        append(key.GeometryProgramWordCount);
        append(key.GeometrySwizzleWordCount);
        for (const uint32_t word : key.InterfaceWords) {
            append(word);
        }
        return hash;
    }
};

struct Oot3dPicaVulkanCachedVertexStructuralState {
    uint64_t ShaderStateKey = 0;
    uint64_t CanonicalProgramId = 0;
};

struct Oot3dPicaVulkanCachedUberFragment {
    bool Available = false;
    uint64_t StateKey = 0;
    std::shared_ptr<const std::string> Source;
    Oot3d::Renderer::PicaShaderSourceIdentity Identity;
    Oot3d::Renderer::PicaShaderHookLayout Hooks;
};

struct Oot3dPicaVulkanShaderSourceCache {
    Oot3dPicaTevMode TevMode = Oot3dPicaTevMode::Specialized;
    // Generate each specialized fragment program's parametric pair. The
    // specialized state key determines every input of the parametric program.
    bool UberFragments = false;
    std::unordered_map<uint64_t, Oot3dPicaVulkanCachedUberFragment>
        UberFragmentsBySpecializedKey;
    std::unordered_map<uint64_t, Oot3dPicaVulkanCachedShaderSource>
        VertexSources;
    std::unordered_map<uint64_t, Oot3dPicaVulkanCachedShaderSource>
        FragmentSources;
    std::unordered_map<
        uint64_t,
        std::shared_ptr<const Oot3dPicaTemporalVertexProgram>>
        VertexTemporalPrograms;
    std::unordered_map<uint64_t, Oot3d::Renderer::PicaShaderHookLayout>
        FragmentHooks;
    // Exact key equality makes the shortcut collision-safe; the public
    // deterministic FNV identities remain unchanged even if the host hash
    // function collides.
    std::unordered_map<
        Oot3dPicaVulkanVertexStructuralStateKey,
        Oot3dPicaVulkanCachedVertexStructuralState,
        Oot3dPicaVulkanVertexStructuralStateKeyHash>
        VertexStructuralStates;
    // Fixed (default attribute) bindings by content hash. The defaults barely
    // change, so a warm build shares these bytes instead of allocating them.
    std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint8_t>>>
        FixedBindingBytes;
    uint64_t VertexHits = 0;
    uint64_t VertexMisses = 0;
    uint64_t FragmentHits = 0;
    uint64_t FragmentMisses = 0;
};

struct Oot3dPicaVertexSemanticLocations {
    uint8_t Position = 0xff;
    uint8_t TexCoord0 = 0xff;
};

// CMB SEPD/VATR stores position first and UV0 after the optional normal and
// color streams. Resolve those asset semantics through the live PICA
// attribute-to-input map instead of assuming fixed shader input locations.
Oot3dPicaVertexSemanticLocations ResolveOot3dCmbVertexSemanticLocations(
    const Oot3dPicaDecodedDrawState& state);

bool BuildOot3dPicaVulkanDrawPlan(
    const Oot3dPicaDrawSubmission& submission,
    Oot3dPicaVulkanDrawPlan& plan,
    std::string* error = nullptr,
    Oot3dPicaVulkanShaderSourceCache* shaderCache = nullptr);

bool BuildOot3dPicaVulkanDrawPlanAndConsumeResources(
    Oot3dPicaDrawSubmission& submission,
    Oot3dPicaVulkanDrawPlan& plan,
    std::string* error = nullptr,
    Oot3dPicaVulkanShaderSourceCache* shaderCache = nullptr);

// A plan restored from a visual savestate keeps its specialized program but
// not its register packet. Its always-available pair is the parametric
// program of its structural configuration (which the decisions of the
// specialized program drive like any other). Plans without typed fragment
// features (old savestates) or with a shadow-producing output keep no pair.
void AttachOot3dPicaRestoredUberFragment(Oot3dPicaVulkanDrawPlan& plan);

// Offline pipeline metadata only. Shares the exact live vertex-layout planner;
// no texture/index/vertex payload is needed or fabricated. Not a drawable plan.
bool BuildOot3dPicaVulkanPipelinePlan(
    const Oot3dPicaDrawSubmission& submission,
    Oot3dPicaVulkanDrawPlan& plan,
    std::string* error = nullptr,
    Oot3dPicaVulkanShaderSourceCache* shaderCache = nullptr);

} // namespace Oot3dNativeGame
