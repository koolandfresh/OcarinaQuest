#include "oot3d_native_pica_vulkan_bridge.h"
#include "oot3d_native_vertex_binaries.h"
#include "oot3d_vr_court_wall.h"
#include "oot3d_static_shadow_actor_catalog.h"
#include "oot3d_vr_arms.h"
#include "oot3d_vr_body.h"

#include "fast/extension/pica_uniform_layout.h"
#include "fast/renderer3ds/pica_draw_coverage.h"
#include "fast/renderer3ds/pica_shader_source_identity.h"
#include "fast/extension/directional_shadows.h"
#include "fast/extension/sample_view.h"
#include "fast/vr/vr_head.h"
#include "fast/vr/vr_market_clusters.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <optional>
#if defined(__ANDROID__)
#include <dlfcn.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Oot3dNativeGame {
std::span<const Fast::Renderer3ds::PicaVertexArtifact> NativePicaVertexProgramFamily(bool additionalOnly) {
    return additionalOnly ? AdditionalTitleVertexArtifacts() : TitleVertexArtifacts();
}
std::span<const Fast::Renderer::PassShaderArtifact> NativePicaTitlePassPrograms() {
    return TitlePassArtifacts();
}
namespace {

template <typename Destination, typename Source>
Destination SameValueEnum(Source source) {
    return static_cast<Destination>(static_cast<uint8_t>(source));
}

std::array<uint8_t, Fast::Extension::kPicaPackedVertexUniformSize>
PackVertexUniforms(
    const Oot3dPicaVertexUniformState& uniforms, bool flipViewport) {
    std::array<uint8_t, Fast::Extension::kPicaPackedVertexUniformSize> bytes{};
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedVertexBooleanMaskOffset,
                &uniforms.BooleanMask,
                sizeof(uniforms.BooleanMask));
    const int32_t flip = flipViewport ? 1 : 0;
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedVertexFlipViewportOffset,
                &flip, sizeof(flip));
    std::memcpy(bytes.data() + Fast::Extension::kPicaPackedVertexIntegerOffset,
                uniforms.Integers.data(),
                sizeof(uniforms.Integers));
    std::memcpy(bytes.data() + Fast::Extension::kPicaPackedVertexFloatOffset,
                uniforms.Floats.data(),
                sizeof(uniforms.Floats));
    return bytes;
}

std::array<uint8_t, Fast::Extension::kPicaPackedFragmentUniformSize>
PackFragmentUniforms(
    const Oot3dPicaFragmentUniformState& uniforms,
    const Oot3dPicaViewportState& viewport) {
    std::array<uint8_t, Fast::Extension::kPicaPackedFragmentUniformSize> bytes{};
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentTevConstantsOffset,
                uniforms.TevConstants.data(),
                sizeof(uniforms.TevConstants));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentCombinerBufferOffset,
                uniforms.CombinerBufferColor.data(),
                sizeof(uniforms.CombinerBufferColor));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentAlphaReferenceOffset,
                &uniforms.AlphaReference, sizeof(uniforms.AlphaReference));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentDepthScaleOffset,
                &viewport.DepthRange,
                sizeof(viewport.DepthRange));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentDepthOffsetOffset,
                &viewport.NearPlane,
                sizeof(viewport.NearPlane));
    const int32_t wBuffering = viewport.ZBuffering ? 0 : 1;
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentWBufferingOffset,
                &wBuffering,
                sizeof(wBuffering));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentFogColorOffset,
                uniforms.FogColor.data(),
                sizeof(uniforms.FogColor));
    for (size_t pair = 0; pair < 64U; ++pair) {
        std::array<float, 4> packed{
            uniforms.FogLut[pair * 2U][0],
            uniforms.FogLut[pair * 2U][1],
            uniforms.FogLut[pair * 2U + 1U][0],
            uniforms.FogLut[pair * 2U + 1U][1]};
        std::memcpy(bytes.data() +
                        Fast::Extension::kPicaPackedFragmentFogLutOffset +
                        pair * sizeof(packed),
                    packed.data(), sizeof(packed));
    }
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentTextureLodBiasOffset,
                uniforms.TextureLodBias.data(),
                sizeof(uniforms.TextureLodBias));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentLightingSpecular0Offset,
                uniforms.Lighting.Specular0.data(),
                sizeof(uniforms.Lighting.Specular0));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentLightingSpecular1Offset,
                uniforms.Lighting.Specular1.data(),
                sizeof(uniforms.Lighting.Specular1));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentLightingDiffuseOffset,
                uniforms.Lighting.Diffuse.data(),
                sizeof(uniforms.Lighting.Diffuse));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentLightingAmbientOffset,
                uniforms.Lighting.Ambient.data(),
                sizeof(uniforms.Lighting.Ambient));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentLightingPositionOffset,
                uniforms.Lighting.Position.data(),
                sizeof(uniforms.Lighting.Position));
    std::memcpy(
        bytes.data() +
            Fast::Extension::kPicaPackedFragmentLightingSpotDirectionOffset,
        uniforms.Lighting.SpotDirection.data(),
        sizeof(uniforms.Lighting.SpotDirection));
    std::memcpy(bytes.data() +
                    Fast::Extension::kPicaPackedFragmentLightingAttenuationOffset,
                uniforms.Lighting.Attenuation.data(),
                sizeof(uniforms.Lighting.Attenuation));
    std::memcpy(
        bytes.data() +
            Fast::Extension::kPicaPackedFragmentLightingGlobalAmbientOffset,
        uniforms.Lighting.GlobalAmbient.data(),
        sizeof(uniforms.Lighting.GlobalAmbient));
    std::memcpy(
        bytes.data() +
            Fast::Extension::kPicaPackedFragmentShadowTextureBiasOffset,
        &uniforms.ShadowTextureBias, sizeof(uniforms.ShadowTextureBias));
    std::memcpy(
        bytes.data() +
            Fast::Extension::kPicaPackedFragmentShadowOrthographicOffset,
        &uniforms.ShadowOrthographic, sizeof(uniforms.ShadowOrthographic));
    std::memcpy(
        bytes.data() +
            Fast::Extension::kPicaPackedFragmentShadowBiasConstantOffset,
        &uniforms.ShadowBiasConstant, sizeof(uniforms.ShadowBiasConstant));
    std::memcpy(
        bytes.data() +
            Fast::Extension::kPicaPackedFragmentShadowBiasLinearOffset,
        &uniforms.ShadowBiasLinear, sizeof(uniforms.ShadowBiasLinear));
    static_assert(sizeof(uniforms.TevProgram) == 112U);
    std::memcpy(bytes.data() + Fast::Extension::kPicaPackedFragmentTevProgramOffset,
                &uniforms.TevProgram, sizeof(uniforms.TevProgram));
    static_assert(sizeof(uniforms.LightingProgram) == 256U);
    std::memcpy(bytes.data() + Fast::Extension::kPicaPackedFragmentLightingProgramOffset,
                &uniforms.LightingProgram, sizeof(uniforms.LightingProgram));
    std::memcpy(bytes.data() + Fast::Extension::kPicaPackedFragmentControlOffset,
                uniforms.FragmentControl.data(), sizeof(uniforms.FragmentControl));
    std::memcpy(bytes.data() + Fast::Extension::kPicaPackedFragmentProcTexOffset,
                &uniforms.ProcTexProgram, sizeof(uniforms.ProcTexProgram));
    return bytes;
}

// VR first person: Link's own model (the player actor's draws: actor id 0) is not in the eyes'
// pictures; the camera is inside his head.
bool HiddenInVr(const Oot3dPicaVulkanDrawPlan& plan) {
    const uint64_t identity = plan.Composition.NativeActorIdentity;
    if (identity == 0U || (identity >> 32U) != 0U || !Fast::Vr::HidePlayerModel()) return false;
    // The Hover Boots' glow under his feet stays (its own model, drawn with his)
    const uint64_t glow = Fast::Vr::PlayerHoverGlow();
    if (glow != 0U && plan.Composition.TemporalIdentity.Instance == glow) return false;
    // The item he holds up as he receives it stays (its own models, drawn with his)
    if (Fast::Vr::PlayerGetItemModel(plan.Composition.TemporalIdentity.Instance)) return false;
    // His own model keeps only his hands (Majora's Mask VR's first person): those draws stay
    const uint64_t hands = Fast::Vr::PlayerHandsRenderer();
    return hands == 0U || plan.Composition.TemporalIdentity.Instance != hands;
}

// First person's hands (the draws of Link's model it keeps)
bool PlayerHandDraw(const Oot3dPicaVulkanDrawPlan& plan) {
    const uint64_t identity = plan.Composition.NativeActorIdentity;
    const uint64_t hands = Fast::Vr::PlayerHandsRenderer();
    return hands != 0U && identity != 0U && (identity >> 32U) == 0U && Fast::Vr::HidePlayerModel() &&
           plan.Composition.TemporalIdentity.Instance == hands;
}

// A shield is a closed mesh, unlike the open glove. Keep its original
// winding test so the outside cannot draw through the inside when close to
// the eyes. Covers the child's back-mounted Hylian mesh and both Mirror
// passes. The fist draws separately.
bool ShieldSurface(const Oot3dPicaVulkanDrawPlan& plan) {
    if (plan.Textures.empty()) return false;
    switch (plan.Textures.front().NativeContentHash) {
    case 0x7B818CB649F61CE0ULL: // Hylian
    case 0xE4D3D959602D3F29ULL: // Deku
    case 0xEEB82A5281645912ULL: // Mirror
        return true;
    default:
        return false;
    }
}

// First person's whole body or arms are in the picture being drawn
bool LinkBodyOrArms() {
    return Oot3dVrBody::gShown.load(std::memory_order_relaxed) ||
           Oot3dVrArms::gShown.load(std::memory_order_relaxed) != Oot3dVrArms::Shown::None;
}

// The tunic of first person's whole body or arms (vr.cfg show_body, show_arms): cloth with an outside and a lining in
// one place, which needs the game's culling: with both sides drawn, the lining shows through. His other parts stay drawn on both sides: they
// carry the caps that close his gloves at the wrist. Told by its size, which no hand has; the adult's shares his with his
// legs' part, which has the texture of his boots, and the tunic one of its own in each colour.
bool PlayerTunicDraw(const Oot3dPicaVulkanDrawPlan& plan) {
    return LinkBodyOrArms() && !plan.Textures.empty() && Oot3dVrArms::TunicDraw(plan.VertexCount, plan.Textures.front().NativeContentHash) &&
           PlayerHandDraw(plan);
}

// The game's near plane cuts through the fingers and the instrument at the mouth.
// Keep xy, w and ordinary scene depth. Compress only the closest vertices into the
// front of the depth buffer, from 1.5 units up to the intersection with z = w - 7
// (about 8.4 units). The positive slope keeps the hand and its item depth ordered.
void ExtendHandDepth(Oot3d::Renderer::PicaDrawView& draw) {
    using namespace Fast::Renderer3ds;
    auto& program = draw.TemporalVertexProgram;
    if (!program.ValidFor(draw.VertexShaderSource) || !draw.VertexShaderSourceIdentity.Available()) return;
    constexpr std::string_view depth =
        "    gl_Position.z = max(gl_Position.z, 0.2 * (gl_Position.w - 1.5));\n";
    struct HandShader {
        std::string Source, Previous;
        PicaShaderSourceIdentity Identity;
    };
    static thread_local std::unordered_map<uint64_t, HandShader> shaders;
    auto [it, added] = shaders.try_emplace(draw.VertexShaderSourceIdentity.Id);
    auto& shader = it->second;
    auto& end = program.Hooks.Offsets[static_cast<size_t>(PicaVertexShaderHook::MainBodyEnd)];
    if (added) {
        shader.Source = draw.VertexShaderSource;
        shader.Source.insert(end, depth);
        shader.Previous = program.PreviousMainBody;
        shader.Previous.append(depth);
        shader.Identity = IdentifyPicaShaderSource(shader.Source);
    }
    end += depth.size();
    program.Hooks.SourceSize = shader.Source.size();
    program.PreviousMainBody = shader.Previous;
    draw.VertexShaderSource = shader.Source;
    draw.VertexShaderSourceIdentity = shader.Identity;
    draw.VertexShaderKey = shader.Identity.Id;
}

// First person's mirrored hands: their draws' winding is flipped, so is their culling. (In a
// mirrored world - Master Quest - the hands are placed as the mirror image of the controllers, a
// second reflection: the hands mirrored in the normal world are the unmirrored ones there.)
bool MirroredHandDraw(const Oot3dPicaVulkanDrawPlan& plan) {
    const uint64_t identity = plan.Composition.NativeActorIdentity;
    const uint64_t hands = Fast::Vr::PlayerHandsRenderer();
    return hands != 0U && identity != 0U && (identity >> 32U) == 0U && Fast::Vr::HidePlayerModel() &&
           Fast::Vr::PlayerHandsMirrored() != Fast::Vr::WorldMirrored() &&
           plan.Composition.TemporalIdentity.Instance == hands;
}

// The Lens of Truth in the eyes, as Majora's Mask VR does it. The game keeps all of the lens's logic (on and off,
// the magic, which actors react: the composition tracker marks the draws, Oot3dPicaLensRole). It draws its lens for
// the 3DS's flat 400 x 240 screen: a mask (a circle in a square, and strips each side) that writes depth where the
// actors it lists next must not show, then those actors, then a purple haze outside the circle. In the eyes that
// screen spans the whole view, the circle a huge tall oval.
// Here the eyes have ONE disc instead, fixed to the head: kVrLensDiscRadius at kVrLensDiscDistance straight ahead,
// seen by each eye from where it is, so both eyes see the same disc in space. The game's mask draw writes its depth
// over the disc's own shape (outside the disc when the room's lens shows its actors, inside it when it hides them), its
// colour not written; its actors are drawn as the game draws them, so they are kept to the disc, or out of it, as
// on the 3DS; the game's haze draw lays its colour over the eye outside the disc. Draws whose mesh or projection is
// not the game's are drawn as the game draws them. TRIAEVUM_VR_LENS=0 (tests): the game's own drawing.
constexpr float kVrLensDiscRadius = 0.75F;     // metres at kVrLensDiscDistance: about 37 degrees (MM VR's)
constexpr float kVrLensDiscDistance = 1.0F;    // metres ahead of the head
constexpr int kVrLensDiscSegments = 96;

struct VrLensDraw {
    Oot3dPicaLensRole Role = Oot3dPicaLensRole::None;
    std::vector<uint8_t> Positions, TextureCoordinates, Indices;
    uint32_t IndexCount = 0U;
    bool Stereo = false;   // single-pass stereo: the right eye's uniforms in StereoUniforms
    std::array<uint8_t, Fast::Extension::kPicaPackedVertexUniformSize> StereoUniforms{};
};

// The once-a-second line while the lens is on (stderr, and the Android log, tag "TRIAEVUM_VR lens")
struct VrLensCounts {
    uint64_t MaskEyes = 0U, SurroundEyes = 0U, MaskedDraws = 0U, GameDrawn = 0U, Pictures = 0U;
    int Mode = 0;   // 1 shown inside the disc, 2 hidden inside it
};
std::mutex gVrLensMutex;
thread_local bool gVrLensSubmit = false;   // a draw being submitted (not prepared, nor looked at)
VrLensCounts gVrLensCounts;
std::chrono::steady_clock::time_point gVrLensSince{};

void VrLensLog(const char* line) {
    std::fprintf(stderr, "TRIAEVUM_VR lens: %s\n", line);
#if defined(__ANDROID__)
    using Print = int (*)(int, const char*, const char*, ...);
    static const Print print = [] {
        void* library = dlopen("liblog.so", RTLD_NOW);
        return library != nullptr ? reinterpret_cast<Print>(dlsym(library, "__android_log_print")) : nullptr;
    }();
    if (print != nullptr) print(4 /* ANDROID_LOG_INFO */, "TRIAEVUM_VR lens", "%s", line);
#endif
}

void VrLensCount(Oot3dPicaLensRole role, int eyes, bool gameDrawn) {
    if (!gVrLensSubmit) return;
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(gVrLensMutex);
    auto& c = gVrLensCounts;
    if (gameDrawn) c.GameDrawn += static_cast<uint64_t>(eyes);
    else if (role == Oot3dPicaLensRole::RevealMask || role == Oot3dPicaLensRole::HideMask) {
        c.MaskEyes += static_cast<uint64_t>(eyes);
        c.Mode = role == Oot3dPicaLensRole::RevealMask ? 1 : 2;
    } else if (role == Oot3dPicaLensRole::Haze) c.SurroundEyes += static_cast<uint64_t>(eyes);
    else c.MaskedDraws += static_cast<uint64_t>(eyes);
    if (gVrLensSince == std::chrono::steady_clock::time_point{}) gVrLensSince = now;
    if (now - gVrLensSince < std::chrono::seconds(1)) return;
    char line[320];
    std::snprintf(line, sizeof(line),
                  "on (%s), the last %.1f s: disc mask drawn in %llu eye passes, surround in %llu, %llu lens-reactive "
                  "draws masked (eye draws), %llu lens draws left to the game",
                  c.Mode == 1 ? "its actors shown only inside the disc" : c.Mode == 2 ? "its actors hidden inside the disc"
                                                                                       : "no mask seen",
                  std::chrono::duration<double>(now - gVrLensSince).count(), static_cast<unsigned long long>(c.MaskEyes),
                  static_cast<unsigned long long>(c.SurroundEyes), static_cast<unsigned long long>(c.MaskedDraws),
                  static_cast<unsigned long long>(c.GameDrawn));
    VrLensLog(line);
    c = {};
    gVrLensSince = now;
}

// The disc and its surround in the game's mesh's units, for one eye, or false (then the game's draw is left as it
// is). The game's flat projection and the mesh's placement on its screen are checked (screen x = 200 - X / 4 across
// the view, y = 120 - Y / 4 down it; that screen spans the view the eyes are drawn with), and its vertex layout:
// positions float x 3 (binding 0), texture coordinates short x 2 (binding 1, 16384 to 1).
bool PrepareVrLensDraw(const Oot3dPicaVulkanDrawPlan& plan,
                       std::span<const Oot3dPicaVulkanVertexBinding> vertexBindings,
                       std::array<uint8_t, Fast::Extension::kPicaPackedVertexUniformSize>& uniforms, VrLensDraw* out) {
    static const bool enabled = [] {
        const char* value = std::getenv("TRIAEVUM_VR_LENS");
        return value == nullptr || value[0] != '0';
    }();
    const auto role = static_cast<Oot3dPicaLensRole>(plan.Composition.NativeLens);
    if (role == Oot3dPicaLensRole::None) return false;
    const int eye = Fast::Vr::RenderEye();
    if ((eye != 0 && eye != 1 && eye != Fast::Vr::kRenderBothEyes) || Fast::Vr::RenderCinema()) return false;
    const int eyes = eye == Fast::Vr::kRenderBothEyes ? 2 : 1;
    if (role == Oot3dPicaLensRole::RevealedActor || role == Oot3dPicaLensRole::HiddenActor) {
        if (enabled) VrLensCount(role, eyes, false);
        return false;   // drawn as the game draws it, after the mask
    }
    const auto leave = [&] {
        VrLensCount(role, eyes, true);
        return false;
    };
    if (!enabled) return leave();
    if (Fast::Extension::UsesPicaPerspectiveProjection(uniforms)) return leave();
    float c[24][4];
    std::memcpy(c, uniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset, sizeof(c));
    const auto same = [](float a, float b) { return std::fabs(a - b) < 1.0e-4F; };
    if (!same(c[0][0], 0.0F) || !same(std::fabs(c[0][1]) * 120.0F, 1.0F) || !same(std::fabs(c[1][0]) * 200.0F, 1.0F) ||
        !same(c[1][1], 0.0F) || !same(c[20][0], -0.25F) || !same(c[20][1], 0.0F) || !same(c[20][3], 200.0F) ||
        !same(c[21][0], 0.0F) || !same(c[21][1], -0.25F) || !same(c[21][3], 120.0F))
        return leave();
    const Oot3dPicaVulkanVertexAttribute *position = nullptr, *coordinate = nullptr;
    for (const auto& a : plan.VertexAttributes) {
        if (a.Location == 0U) position = &a;
        if (a.Location == 3U) coordinate = &a;
    }
    if (position == nullptr || coordinate == nullptr || position->Format != Oot3dPicaVertexFormat::Float ||
        position->ComponentCount != 3U || position->ByteOffset != 0U || position->Binding != 0U ||
        coordinate->Format != Oot3dPicaVertexFormat::SignedShort || coordinate->ComponentCount != 2U ||
        coordinate->ByteOffset != 0U || coordinate->Binding != 1U || !plan.Indexed || !plan.IndicesAre16Bit ||
        plan.BaseVertex != 0)
        return leave();
    const Oot3dPicaVulkanVertexBinding *positions = nullptr, *coordinates = nullptr;
    for (const auto& b : vertexBindings) {
        if (b.Binding == 0U) positions = &b;
        if (b.Binding == 1U) coordinates = &b;
    }
    if (positions == nullptr || coordinates == nullptr || positions->ByteStride != 12U || coordinates->ByteStride != 4U ||
        positions->InputRate != Oot3dPicaVertexInputRate::PerVertex ||
        coordinates->InputRate != Oot3dPicaVertexInputRate::PerVertex || positions->ResolvedBytes().size() < 12U)
        return leave();
    // The game's depth for the mask: its mesh's z (one plane)
    float depthZ = 0.0F;
    std::memcpy(&depthZ, positions->ResolvedBytes().data() + 8U, sizeof(depthZ));
    // The view the eyes are drawn with, as tangents (the game's screen spans it)
    auto view = Fast::Vr::PresentedView();
    if (!view.HasFrustum) view = Fast::Vr::LastApplied();
    if (!view.HasFrustum) return leave();
    const float left = std::tan(view.Frustum.Left), right = std::tan(view.Frustum.Right);
    const float up = std::tan(view.Frustum.Up), down = std::tan(view.Frustum.Down);
    if (!(right - left > 0.1F) || !(up - down > 0.1F)) return leave();
    // A direction's tangents (x right, y up) as the mesh's X and Y
    const auto meshX = [&](float tangent) { return 800.0F - 1600.0F * (tangent - left) / (right - left); };
    const auto meshY = [&](float tangent) { return 480.0F - 960.0F * (up - tangent) / (up - down); };
    // Each eye sees the disc from its own place on the head (AppliedView::EyeX, along the head's x): its centre at
    // -EyeX / distance. The mesh is made for the left eye (or the eye drawn); the right eye of a single pass takes
    // the difference in its own copy of the uniforms: the placement's X moved (the model rows' w += x * shift)
    static const float testShift = [] {   // Tests: TRIAEVUM_VR_LENS_TEST_SHIFT=<tangent> moves the disc right
        const char* value = std::getenv("TRIAEVUM_VR_LENS_TEST_SHIFT");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    const int meshEye = eye == 1 ? 1 : 0;
    const float centreX = -view.EyeX[meshEye] / kVrLensDiscDistance + testShift;
    const float radius = kVrLensDiscRadius / kVrLensDiscDistance;
    out->Role = role;
    out->Positions.clear(), out->TextureCoordinates.clear(), out->Indices.clear();
    // The texture coordinate every vertex takes: the mask's alpha test is made to pass (the draw), and the haze
    // takes the corner of its circle's square (0, 0: the game's own strips' corner, all haze)
    const int16_t coordinate0[2] = {role == Oot3dPicaLensRole::HideMask ? int16_t{16384} : int16_t{0},
                                    role == Oot3dPicaLensRole::HideMask ? int16_t{16384} : int16_t{0}};
    const auto vertex = [&](float x, float y) {
        const float p[3] = {x, y, depthZ};
        const auto bytes = reinterpret_cast<const uint8_t*>(p);
        out->Positions.insert(out->Positions.end(), bytes, bytes + sizeof(p));
        const auto tb = reinterpret_cast<const uint8_t*>(coordinate0);
        out->TextureCoordinates.insert(out->TextureCoordinates.end(), tb, tb + sizeof(coordinate0));
    };
    const auto triangle = [&](uint16_t a, uint16_t b, uint16_t d) {
        const uint16_t k[3] = {a, b, d};
        const auto kb = reinterpret_cast<const uint8_t*>(k);
        out->Indices.insert(out->Indices.end(), kb, kb + sizeof(k));
    };
    const float cx = meshX(centreX), cy = meshY(0.0F);
    if (role == Oot3dPicaLensRole::HideMask) {
        // The disc: a fan round its centre
        vertex(cx, cy);
        for (int i = 0; i < kVrLensDiscSegments; ++i) {
            const float angle = static_cast<float>(i) * 6.28318530718F / kVrLensDiscSegments;
            vertex(meshX(centreX + radius * std::cos(angle)), meshY(radius * std::sin(angle)));
        }
        for (int i = 0; i < kVrLensDiscSegments; ++i)
            triangle(0U, static_cast<uint16_t>(1 + i), static_cast<uint16_t>(1 + (i + 1) % kVrLensDiscSegments));
    } else {
        // Everything outside the disc: a ring from its edge out far past the view's edges
        constexpr float kFar = 40.0F;   // times the disc's radius: past any view's corner
        for (int i = 0; i < kVrLensDiscSegments; ++i) {
            const float angle = static_cast<float>(i) * 6.28318530718F / kVrLensDiscSegments;
            const float dx = radius * std::cos(angle), dy = radius * std::sin(angle);
            vertex(meshX(centreX + dx), meshY(dy));
            vertex(meshX(centreX + kFar * dx), meshY(kFar * dy));
        }
        for (int i = 0; i < kVrLensDiscSegments; ++i) {
            const auto a = static_cast<uint16_t>(2 * i), b = static_cast<uint16_t>(2 * i + 1);
            const auto d = static_cast<uint16_t>(2 * ((i + 1) % kVrLensDiscSegments));
            const auto e = static_cast<uint16_t>(d + 1);
            triangle(a, b, e);
            triangle(a, e, d);
        }
    }
    out->IndexCount = static_cast<uint32_t>(out->Indices.size() / 2U);
    // Single-pass stereo: the right eye's copy, the disc moved by the eyes' difference
    out->Stereo = eye == Fast::Vr::kRenderBothEyes;
    if (out->Stereo) {
        const float shiftX = meshX(-view.EyeX[1] / kVrLensDiscDistance) - meshX(-view.EyeX[0] / kVrLensDiscDistance);
        out->StereoUniforms = uniforms;
        uint8_t* rows = out->StereoUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset;
        for (uint32_t row = 20U; row < 23U; ++row) {
            float r[4];
            std::memcpy(r, rows + row * 16U, sizeof(r));
            r[3] += r[0] * shiftX;
            std::memcpy(rows + row * 16U, r, sizeof(r));
        }
    }
    static bool told = false;
    if (!told) {
        told = true;
        char line[320];
        std::snprintf(line, sizeof(line),
                      "the disc %.2f m wide at %.1f m (tangent %.3f), straight ahead, each eye from its own place "
                      "(%.3f, %.3f m); the view %.3f..%.3f across, %.3f..%.3f up; the game's mask at z %.3f",
                      2.0F * kVrLensDiscRadius, kVrLensDiscDistance, radius, view.EyeX[0], view.EyeX[1], left, right,
                      down, up, depthZ);
        VrLensLog(line);
    }
    VrLensCount(role, eyes, false);
    return true;
}

// The alpha test's reference that never discards, for its function (DecodeOot3dPicaAlphaTest; PICA: 0 never,
// 1 always, 2 equal, 3 not equal, 4 less, 5 less or equal, 6 greater, 7 greater or equal), or none
std::optional<int32_t> AlphaReferenceKeepingAll(uint8_t function) {
    switch (function) {
    case 3U: return -1;    // discards alpha == reference
    case 4U: return 256;   // discards alpha >= reference
    case 5U: return 255;   // discards alpha > reference
    case 6U: return -1;    // discards alpha <= reference
    case 7U: return 0;     // discards alpha < reference
    default: return std::nullopt;
    }
}

// The native vertex program already shades each surface from up to three selected lights. Change only
// the RGB rows of that draw's packed copy, before the second eye is made. Preserve the captured frame.
void BalanceVrVertexLights(const Oot3dPicaVulkanDrawPlan& plan, const Oot3dPicaVertexUniformState& uniforms,
                           const Fast::Renderer3ds::PicaNativeLightBinding& binding,
                           std::array<uint8_t, Fast::Extension::kPicaPackedVertexUniformSize>& packed) {
    // PICA often leaves the blend unit on with identity RGB factors. Such draws still replace the
    // destination (the same opaque-colour rule as PicaDrawReceivesRimLight). Alpha is untouched.
    const auto& merger = plan.State.OutputMerger;
    const auto& blend = merger.Blend;
    if (plan.CompositionDomain != Oot3dPicaCompositionDomain::Scene ||
        plan.Composition.Layer != Oot3dPicaCompositionLayer::OpaqueWorld || plan.Composition.NativeProjectedShadow ||
        plan.Composition.IsolatedLighting || plan.Composition.NativeLens != 0U || merger.FragmentOperationMode != 0U ||
        (blend.Enabled && (blend.ColorEquation != Oot3dPicaBlendEquation::Add ||
                           blend.SourceColor != Oot3dPicaBlendFactor::One ||
                           blend.DestinationColor != Oot3dPicaBlendFactor::Zero)) ||
        !merger.Depth.TestEnabled || !merger.Depth.WriteEnabled ||
        plan.FragmentFeatures.FragmentLightingEnabled || !plan.VertexShader.TemporalProgram) return;
    const auto* scene = binding.SceneDirectionals.get();
    if (!scene || !scene->Count || scene->Count > scene->Lights.size() ||
        (scene->BakedOutdoorRoom && !plan.Composition.NativeActorGeometry)) return;
    const auto& hooks = plan.VertexShader.TemporalProgram->Hooks;
    const auto* layout = hooks.SurfaceProgram();
    if (!layout || !layout->VertexLightsReconstructed || !(uniforms.BooleanMask & (1U << layout->LightingBooleanUniform)))
        return;
    // Match the game's enable comparison and slot order (ReadPicaNativeSurfaceLighting). A point light,
    // an unknown owner and a surface lit only by ambient or baked colour retain their native values.
    const auto& rows = uniforms.Floats;
    const auto& material = rows[layout->DiffuseUniform];
    const float enabled = rows[layout->LightEnabledValue.Uniform][layout->LightEnabledValue.Component];
    const auto scale = [&](uint32_t index, float gain) {
        const auto& rgb = rows[index];
        const float adjusted[3] = {rgb[0] * gain, rgb[1] * gain, rgb[2] * gain};
        std::memcpy(packed.data() + Fast::Extension::kPicaPackedVertexFloatOffset + 16U * index, adjusted, sizeof(adjusted));
    };
    float lift = 0.0F;
    for (size_t i = 0; i < layout->LightDirectionUniforms.size(); ++i) {
        const auto& source = binding.Sources[i];
        if (source.Kind != Fast::Renderer3ds::PicaNativeLightSource::Type::Directional || !source.SourceIdentity)
            continue;
        const uint32_t first = layout->LightDirectionUniforms[i];
        if (rows[first][3] != enabled) continue;
        bool environment = false;
        for (uint32_t j = 0; j < scene->Count; ++j)
            environment |= scene->Lights[j].SourceIdentity == source.SourceIdentity;
        if (!environment) continue;
        const auto& diffuse = rows[first + 1U];
        const float peak = std::max({diffuse[0], diffuse[1], diffuse[2]});
        if (!(peak > 0.0F && peak < 1.0F) ||
            !(diffuse[0] * material[0] > 0.0F || diffuse[1] * material[1] > 0.0F || diffuse[2] * material[2] > 0.0F))
            continue;
        // One gain for RGB preserves hue. Roll off near white and keep the original highlight ceiling.
        const float gain = 0.24F * (1.0F - peak);
        scale(first + 1U, 1.0F + gain);
        lift = std::max(lift, peak * gain);
    }
    if (!(lift > 0.0F)) return;
    // Only trade ambient for light actually added. The reduction peaks at
    // 6% in the midtones and vanishes at both black and full intensity.
    const uint32_t first = layout->LightDirectionUniforms[0];
    if (rows[first][3] == enabled) scale(first + 2U, 1.0F - lift);
    static const bool trace = std::getenv("TRIAEVUM_VR_VERTEX_LIGHT_TRACE") != nullptr;
    if (trace) {
        static thread_local uint32_t count[4]{};
        const int eye = Fast::Vr::RenderEye();
        const auto n = ++count[eye];
        if (n <= 4U || n % 4096U == 0U)
            std::fprintf(stderr, "TRIAEVUM_VR vertex light eye=%d count=%u actor=%d lift=%.3f\n",
                         eye, n, plan.Composition.NativeActorGeometry ? 1 : 0, lift);
    }
}

// Builds the backend view of a plan and hands it to `consume`; the view and
// the packed state it references live only for that call. A view without
// fragment state carries no fragment uniforms or textures.
template <typename Consume>
bool WithOot3dPicaVulkanDrawView(
    const Oot3dPicaVulkanDrawPlan& plan, std::string* error,
    uint64_t renderTargetNamespace,
    const Oot3dPicaVulkanDrawOverrides* overrides,
    Oot3dPicaVulkanDrawBridgeTiming* timing, bool fragmentState,
    Consume&& consume) {
    using Clock = std::chrono::steady_clock;
    auto phaseStart =
        timing != nullptr ? Clock::now() : Clock::time_point{};
    const auto& vertexUniformState = overrides != nullptr && overrides->VertexUniforms != nullptr
                                         ? *overrides->VertexUniforms
                                         : plan.VertexShader.Uniforms;
    const auto& fragmentUniformState = overrides != nullptr && overrides->FragmentUniforms != nullptr
                                           ? *overrides->FragmentUniforms
                                           : plan.FragmentShader.Uniforms;
    const auto& viewport =
        overrides != nullptr && overrides->Viewport != nullptr ? *overrides->Viewport : plan.State.Viewport;
    const auto& vertexBindings =
        overrides != nullptr && overrides->VertexBindings != nullptr ? *overrides->VertexBindings : plan.VertexBindings;
    const auto& blendConstantColor = overrides != nullptr && overrides->BlendConstantColor != nullptr
                                         ? *overrides->BlendConstantColor
                                         : plan.State.OutputMerger.Blend.ConstantColor;
    auto vertexUniforms = PackVertexUniforms(vertexUniformState, plan.State.Framebuffer.Flipped);
    static const bool perspectiveTrace = std::getenv("TRIAEVUM_VR_PERSPECTIVE_TRACE") != nullptr;
    if (perspectiveTrace && Fast::Vr::RenderEye() == 0 && Fast::Extension::UsesPicaPerspectiveProjection(vertexUniforms) &&
        !Fast::Extension::DecodePicaPerspectiveProjection(vertexUniforms)) {
        static uint32_t undecoded = 0U;
        if (++undecoded <= 40U || undecoded % 2000U == 0U) {
            float rows[16];
            std::memcpy(rows, vertexUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset, sizeof(rows));
            std::fprintf(stderr,
                         "TRIAEVUM_VR_PERSPECTIVE_UNDECODED #%u pc=0x%08X rows=[%.4g %.4g %.4g %.4g | %.4g %.4g %.4g "
                         "%.4g | %.4g %.4g %.4g %.4g | %.4g %.4g %.4g %.4g]\n",
                         undecoded, plan.Composition.SourcePc, rows[0], rows[1], rows[2], rows[3], rows[4], rows[5],
                         rows[6], rows[7], rows[8], rows[9], rows[10], rows[11], rows[12], rows[13], rows[14], rows[15]);
        }
    }
    if (perspectiveTrace && Fast::Vr::RenderEye() == 0) {
        static std::vector<uint64_t> seen;
        const bool perspective = Fast::Extension::UsesPicaPerspectiveProjection(vertexUniforms);
        const uint64_t key = (uint64_t{plan.Composition.SourcePc} << 32U) ^ plan.Composition.NativeValue ^
                             (perspective ? 1ULL << 63U : 0ULL) ^ (uint64_t{plan.State.OutputMerger.Blend.Enabled} << 62U) ^
                             (uint64_t{plan.VertexCount} * 0x9E3779B97F4A7C15ULL) ^
                             (plan.Textures.empty() ? 0ULL : uint64_t{plan.Textures[0].State.PhysicalAddress} << 16U);
        if (seen.size() < 4000U && std::find(seen.begin(), seen.end(), key) == seen.end()) {
            seen.push_back(key);
            float rows[16];
            std::memcpy(rows, vertexUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset, sizeof(rows));
            std::fprintf(stderr,
                         "TRIAEVUM_VR_PERSPECTIVE pc=0x%08X value=0x%08X actor=0x%llX persp=%d fb=%ux%u blend=%d "
                         "depth=%d/%d verts=%u rows=[%.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g | "
                         "%.3g %.3g %.3g %.3g]",
                         plan.Composition.SourcePc, plan.Composition.NativeValue,
                         static_cast<unsigned long long>(plan.Composition.NativeActorIdentity), perspective ? 1 : 0,
                         static_cast<unsigned>(plan.State.Framebuffer.Width),
                         static_cast<unsigned>(plan.State.Framebuffer.Height),
                         plan.State.OutputMerger.Blend.Enabled ? 1 : 0,
                         plan.State.OutputMerger.Depth.TestEnabled ? 1 : 0,
                         plan.State.OutputMerger.Depth.WriteEnabled ? 1 : 0, plan.VertexCount, rows[0], rows[1],
                         rows[2], rows[3], rows[4], rows[5], rows[6], rows[7], rows[8], rows[9], rows[10], rows[11],
                         rows[12], rows[13], rows[14], rows[15]);
            for (const auto& texture : plan.Textures)
                if (texture.State.Enabled)
                    std::fprintf(stderr, " tex%u=0x%08X %ux%u", static_cast<unsigned>(texture.Slot),
                                 texture.State.PhysicalAddress, static_cast<unsigned>(texture.State.Width),
                                 static_cast<unsigned>(texture.State.Height));
            std::fprintf(stderr, "\n");
        }
    }
    // TRIAEVUM_VR_HAND_TRACE: the hands' draws - their part, model and view rows, bone palette - now and then
    if (static const bool handTrace = std::getenv("TRIAEVUM_VR_HAND_TRACE") != nullptr;
        handTrace && Fast::Vr::RenderEye() != 1 && PlayerHandDraw(plan)) {
        static uint32_t traced = 0U;
        if (++traced % 97U == 1U && traced < 40000U) {
            const auto* hooks = plan.VertexShader.TemporalProgram != nullptr ? &plan.VertexShader.TemporalProgram->Hooks : nullptr;
            const auto* transform = hooks != nullptr && hooks->Valid() &&
                                            hooks->Has(Fast::Renderer3ds::PicaVertexShaderSemantic::TransformProgram)
                                        ? hooks->TransformProgram() : nullptr;
            const auto* skeleton = hooks != nullptr && hooks->Valid() ? hooks->SkeletonProgram() : nullptr;
            const float* f = reinterpret_cast<const float*>(vertexUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset);
            uint32_t booleans = 0U;
            std::memcpy(&booleans, vertexUniforms.data() + Fast::Extension::kPicaPackedVertexBooleanMaskOffset, sizeof(booleans));
            std::string line = "TRIAEVUM_VR_HAND_DRAW part=" + std::to_string(plan.Composition.TemporalIdentity.Part) +
                               " slot=" + std::to_string(plan.Composition.TemporalIdentity.Slot) +
                               " verts=" + std::to_string(plan.VertexCount) + " bools=" + std::to_string(booleans);
            char text[160];
            const auto rows3 = [&](const char* name, uint32_t first) {
                std::snprintf(text, sizeof(text), " %s@%u=[%.3f %.3f %.3f %.1f | %.3f %.3f %.3f %.1f | %.3f %.3f %.3f %.1f]", name,
                              first, f[first * 4 + 0], f[first * 4 + 1], f[first * 4 + 2], f[first * 4 + 3], f[first * 4 + 4],
                              f[first * 4 + 5], f[first * 4 + 6], f[first * 4 + 7], f[first * 4 + 8], f[first * 4 + 9],
                              f[first * 4 + 10], f[first * 4 + 11]);
                line += text;
            };
            if (transform != nullptr) {
                rows3("view", transform->ViewFirstUniform);
                rows3("model", transform->ModelFirstUniform);
            }
            if (skeleton != nullptr) {
                std::snprintf(text, sizeof(text), " palette@%u enable=b%u multi=b%u influences=%u", skeleton->PaletteFirstUniform,
                              skeleton->EnableBooleanUniform, skeleton->MultipleInfluenceBooleanUniform,
                              skeleton->MaximumInfluences);
                line += text;
                for (uint32_t first = skeleton->PaletteFirstUniform, n = 0; first + 3U <= 96U && n < 10U; first += 3U, ++n) {
                    const float* m = f + first * 4U;
                    const float scale = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
                    std::snprintf(text, sizeof(text), " [%u t %.1f %.1f %.1f s %.3f]", n, m[3], m[7], m[11], scale);
                    line += text;
                }
            }
            std::fprintf(stderr, "%s\n", line.c_str());
        }
    }
    auto lightBinding = overrides != nullptr && overrides->LightBinding != nullptr
        ? *overrides->LightBinding : plan.LightBinding;
    // VR (fast/vr/vr_head.h): a perspective draw sees the world from the eye being drawn, where
    // the head is as the picture is drawn.
    bool cinemaDepth = false;
    // Single-pass stereo: the projection's first column before the eye's offset
    float stereoColumn0[4] = {};
    bool stereoPerspective = false;
    if (Fast::Vr::RenderEye() >= 0 && Fast::Extension::UsesPicaPerspectiveProjection(vertexUniforms)) {
        if (fragmentState && Fast::Vr::RenderVertexLighting())
            BalanceVrVertexLights(plan, vertexUniformState, lightBinding, vertexUniforms);
        const auto row = [&](uint32_t uniform) {
            return vertexUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset + uniform * 4U * sizeof(float);
        };
        // The game's projection, widened for its culling: narrowed back to the eyes' (view x and y
        // scaled: columns 0 and 1 of every row, whatever the screen rotation folded into them)
        if (const auto scales = Fast::Extension::DecodePicaPerspectiveProjection(vertexUniforms)) {
            if (const float narrowing = Fast::Vr::RenderProjectionNarrowing(scales->X, scales->Y);
                narrowing != 1.0F) {
                for (uint32_t index = 0; index < 4U; ++index) {
                    float values[4];
                    std::memcpy(values, row(index), sizeof(values));
                    values[0] *= narrowing;
                    values[1] *= narrowing;
                    std::memcpy(row(index), values, sizeof(values));
                }
            }
        }
        // The cinema's 3D (as the 3DS's own): the eye's camera beside the other's, parallel (the
        // headset slides the pictures to put the look-at distance on the screen; an off-axis
        // projection here would not be a plain perspective for the effects and the grass)
        float cinemaShift = 0.0F;
        if (const auto scales = Fast::Extension::DecodePicaPerspectiveProjection(vertexUniforms);
            scales && Fast::Vr::RenderCinemaEye(scales->X, scales->Y, &cinemaShift)) {
            cinemaDepth = true;
            for (uint32_t index = 0; index < 4U; ++index) {
                float values[4];
                std::memcpy(values, row(index), sizeof(values));
                values[3] += values[0] * cinemaShift;
                std::memcpy(row(index), values, sizeof(values));
            }
        }
        // Single-pass stereo (both eyes at once): the projection's first column as the eyes' offsets
        // take it (after the narrowing, before any offset), for the right eye's copy below
        if (Fast::Vr::RenderEye() == Fast::Vr::kRenderBothEyes) {
            for (uint32_t index = 0; index < 4U; ++index) std::memcpy(&stereoColumn0[index], row(index), sizeof(float));
            stereoPerspective = true;
        }
        // The eye's offset: the projection (c0..c3, rows) is multiplied by a view-space
        // translation along x: each row's w takes row.x times the shift, whatever the screen
        // rotation folded into the rows (it stays a plain perspective for the effects).
        if (const float eyeShift = Fast::Vr::RenderEyeShiftUnits(); eyeShift != 0.0F) {
            for (uint32_t index = 0; index < 4U; ++index) {
                float values[4];
                std::memcpy(values, row(index), sizeof(values));
                values[3] += values[0] * eyeShift;
                std::memcpy(row(index), values, sizeof(values));
            }
        }
        // Late hands: first person's hands moved on to where the controllers are as this picture is drawn
        // (RenderHandMotion: a rigid transform of the game camera's view, C) - each hand's bone-palette
        // matrices (MarkVrHandDraws) become C x matrix, before the head's motion below goes on the view
        if ((plan.VrHandSlots[0] | plan.VrHandSlots[1]) != 0U && plan.VertexShader.TemporalProgram != nullptr) {
            const auto& hooks = plan.VertexShader.TemporalProgram->Hooks;
            const auto* skeleton = hooks.Valid() ? hooks.SkeletonProgram() : nullptr;
            float hand[12];
            for (int side = 0; side < 2 && skeleton != nullptr; ++side) {
                if (plan.VrHandSlots[side] == 0U || !Fast::Vr::RenderHandMotion(side, hand)) continue;
                for (uint32_t slot = 0; slot < 16U; ++slot) {
                    const uint32_t first = skeleton->PaletteFirstUniform + slot * 3U;
                    if (((plan.VrHandSlots[side] >> slot) & 1U) == 0U || first + 3U > 96U) continue;
                    float m[3][4], moved[3][4];
                    for (uint32_t index = 0; index < 3U; ++index) std::memcpy(m[index], row(first + index), sizeof(m[index]));
                    for (int i = 0; i < 3; ++i)
                        for (int j = 0; j < 4; ++j)
                            moved[i][j] = hand[i * 4] * m[0][j] + hand[i * 4 + 1] * m[1][j] + hand[i * 4 + 2] * m[2][j] +
                                          (j == 3 ? hand[i * 4 + 3] : 0.0F);
                    for (uint32_t index = 0; index < 3U; ++index) std::memcpy(row(first + index), moved[index], sizeof(moved[index]));
                }
            }
            // Diagnostics (TRIAEVUM_VR_HAND_STEADY_TRACE): each hand's wrist point - its palette matrix with no turn,
            // only a place - as this picture draws it
            for (int side = 0; side < 2 && skeleton != nullptr && Fast::Vr::HandSteadyTrace(); ++side) {
                for (uint32_t slot = 0; slot < 16U; ++slot) {
                    const uint32_t first = skeleton->PaletteFirstUniform + slot * 3U;
                    if (((plan.VrHandSlots[side] >> slot) & 1U) == 0U || first + 3U > 96U) continue;
                    float m[3][4];
                    for (uint32_t index = 0; index < 3U; ++index) std::memcpy(m[index], row(first + index), sizeof(m[index]));
                    bool turn = false;
                    for (int i = 0; i < 3; ++i)
                        for (int j = 0; j < 3; ++j) turn = turn || std::fabs(m[i][j]) > 1.0e-6F;
                    if (turn) continue;
                    const float wrist[3] = {m[0][3], m[1][3], m[2][3]};
                    Fast::Vr::TraceRenderHand(side, wrist);
                    break;
                }
            }
        }
        // First person's arms (oot3d_vr_arms.h): bent for this picture from his shoulders to the hands as moved on above
        if (const auto* arms = overrides != nullptr && overrides->VrArms != nullptr ? overrides->VrArms : plan.VrArms.get();
            arms != nullptr && plan.VertexShader.TemporalProgram != nullptr) {
            const auto& hooks = plan.VertexShader.TemporalProgram->Hooks;
            const auto* skeleton = hooks.Valid() ? hooks.SkeletonProgram() : nullptr;
            float hands[2][12];
            const float* motions[2] = {Fast::Vr::RenderHandMotion(0, hands[0]) ? hands[0] : nullptr,
                                       Fast::Vr::RenderHandMotion(1, hands[1]) ? hands[1] : nullptr};
            Oot3dVrArms::Palettes posed;
            if (skeleton != nullptr && Oot3dVrArms::Pose(*arms, motions, &posed)) {
                const auto set = [&](int slot, const float m[12]) {
                    const uint32_t first = skeleton->PaletteFirstUniform + static_cast<uint32_t>(slot) * 3U;
                    if (slot < 0 || first + 3U > 96U) return;
                    for (uint32_t index = 0; index < 3U; ++index) std::memcpy(row(first + index), m + index * 4U, 4U * sizeof(float));
                };
                // By themselves: what a draw has of the rest of him is drawn to a point in the shoulder, which closes the sleeve
                if (plan.VrArmPart >= 0 && plan.VrArmAlone >= 0) {
                    const float* at = posed.Shoulder[plan.VrArmAlone];
                    const float point[12] = {0.0F, 0.0F, 0.0F, at[0], 0.0F, 0.0F, 0.0F, at[1], 0.0F, 0.0F, 0.0F, at[2]};
                    for (int slot = 0; slot < 16; ++slot)
                        if (((Oot3dVrArms::kParts[plan.VrArmPart].Torso >> slot) & 1U) != 0U) set(slot, point);
                }
                for (int side = 0; side < 2; ++side) {
                    if (plan.VrArmPart >= 0 && (plan.VrArmAlone < 0 || plan.VrArmAlone == side)) {
                        const auto& part = Oot3dVrArms::kParts[plan.VrArmPart];
                        set(part.Upper[side], part.Tunic() ? posed.Sleeve[side] : posed.Upper[side]), set(part.Fore[side], posed.Fore[side]), set(part.Hand[side], posed.Hand[side]);
                    }
                    for (int slot = 0; slot < 16; ++slot)
                        if (((plan.VrForearmSlots[side] >> slot) & 1U) != 0U)
                            set(slot, plan.VrWornOnForearm ? posed.HandForeBone[side] : posed.HandFore[side]);
                }
            }
        }
        // The head's motion since the game's camera update (a rigid view-space transform M) goes
        // on the world-to-view: the program's view rows become M x view, and the WorldToView the
        // effects (lighting, shadows, grass, reflections) read with them likewise.
        float motion[12];
        const Fast::Renderer3ds::PicaVertexTransformLayout* transform = nullptr;
        if (plan.VertexShader.TemporalProgram != nullptr) {
            const auto& hooks = plan.VertexShader.TemporalProgram->Hooks;
            if (hooks.Valid() && hooks.Has(Fast::Renderer3ds::PicaVertexShaderSemantic::TransformProgram))
                transform = hooks.TransformProgram();
        }
        const bool headMoved = Fast::Vr::RenderHeadMotion(motion);
        // An actor's draw that goes with a hand (an arrow, a hook, a chain): the hand's motion first, as the hands' own
        // draws have it, then the head's. The world the effects read is moved by the head alone.
        float whole[12];
        const bool handMoved = plan.VrHandMotion >= 0 && Fast::Vr::RenderHandMotion(plan.VrHandMotion, whole);
        if (headMoved && handMoved) {
            const std::array<float, 12> hand = std::to_array(whole);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j)
                    whole[i * 4 + j] = motion[i * 4] * hand[j] + motion[i * 4 + 1] * hand[4 + j] +
                                       motion[i * 4 + 2] * hand[8 + j] + (j == 3 ? motion[i * 4 + 3] : 0.0F);
        } else if (headMoved) {
            std::copy_n(motion, 12, whole);
        }
        if (headMoved || handMoved) {
            if (transform != nullptr) {
                float view[3][4], moved[3][4];
                for (uint32_t index = 0; index < 3U; ++index)
                    std::memcpy(view[index], row(transform->ViewFirstUniform + index), sizeof(view[index]));
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 4; ++j)
                        moved[i][j] = whole[i * 4] * view[0][j] + whole[i * 4 + 1] * view[1][j] +
                                      whole[i * 4 + 2] * view[2][j] + (j == 3 ? whole[i * 4 + 3] : 0.0F);
                for (uint32_t index = 0; index < 3U; ++index)
                    std::memcpy(row(transform->ViewFirstUniform + index), moved[index], sizeof(moved[index]));
                if (headMoved && lightBinding.WorldToView) {
                    // Column-major: row r of column c is [c * 4 + r]
                    const auto& w = *lightBinding.WorldToView;
                    std::array<float, 16> out = w;
                    for (int c = 0; c < 4; ++c)
                        for (int r = 0; r < 3; ++r)
                            out[c * 4 + r] = motion[r * 4] * w[c * 4] + motion[r * 4 + 1] * w[c * 4 + 1] +
                                             motion[r * 4 + 2] * w[c * 4 + 2] + motion[r * 4 + 3] * w[c * 4 + 3];
                    lightBinding.WorldToView = out;
                }
            } else {
                // No known view rows: the projection takes it (row x M), which some effects then
                // no longer recognise as a perspective for this draw
                for (uint32_t index = 0; index < 4U; ++index) {
                    float values[4], turned[4];
                    std::memcpy(values, row(index), sizeof(values));
                    for (int column = 0; column < 4; ++column)
                        turned[column] = values[0] * whole[column] + values[1] * whole[4 + column] +
                                         values[2] * whole[8 + column] + (column == 3 ? values[3] : 0.0F);
                    std::memcpy(row(index), turned, sizeof(turned));
                }
            }
        }
    }
    // The cinema's 3D: every other draw (flat ones, and the title's logo and text in a
    // perspective of their own) moved so it is on the screen in both eyes: an offset of the
    // picture along the direction view x takes on it (column 0 of the clip x and y rows, whatever
    // the screen rotation), clip += offset w, for flat and perspective draws alike
    if (float flatShift = 0.0F; !cinemaDepth && Fast::Vr::RenderCinemaFlatShift(&flatShift)) {
        // A mirrored world's perspectives have view x mirrored: its direction on the picture is the
        // opposite one, and the offset must still go right
        if (Fast::Vr::WorldMirrored() && Fast::Extension::UsesPicaPerspectiveProjection(vertexUniforms))
            flatShift = -flatShift;
        uint8_t* rows = vertexUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset;
        float r[4][4];
        std::memcpy(r, rows, sizeof(r));
        const float scale = std::sqrt(r[0][0] * r[0][0] + r[1][0] * r[1][0]);
        if (scale > 1.0e-6F) {
            const float u0 = r[0][0] / scale, u1 = r[1][0] / scale;
            for (int column = 0; column < 4; ++column) {
                r[0][column] += flatShift * u0 * r[3][column];
                r[1][column] += flatShift * u1 * r[3][column];
            }
            std::memcpy(rows, r, sizeof(r));
        }
    }
    // VR first person: Link's model stays in the frame's schedule but draws nothing in the eyes:
    // every vertex lands outside the view (clip x = 2 w), so all of it is clipped away
    if (HiddenInVr(plan)) {
        uint8_t* rows = vertexUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset;
        float w[4];
        std::memcpy(w, rows + 3U * sizeof(w), sizeof(w));
        float x[4] = {2.0F * w[0], 2.0F * w[1], 2.0F * w[2], 2.0F * w[3]};
        const float zero[4] = {};
        std::memcpy(rows, x, sizeof(x));
        std::memcpy(rows + sizeof(w), zero, sizeof(zero));
        std::memcpy(rows + 2U * sizeof(w), zero, sizeof(zero));
    }
    // Single-pass stereo: the right eye's uniforms, the left's with the eyes' difference in the
    // projection's offset: each row's w takes row.x times it (the head's motion, on the view rows
    // or folded into the projection, leaves that term as it is: its last row is 0 0 0 1)
    std::array<uint8_t, sizeof(vertexUniforms)> stereoUniforms{};
    bool stereoCopy = false;
    // The Lens of Truth in the eyes: the disc and its surround in the game's lens draws (PrepareVrLensDraw)
    VrLensDraw lens;
    // Interpolated frames can supply their own bindings. Validate the same
    // binding layout that the draw below will replace with the disc.
    const bool lensDrawn = plan.Composition.NativeLens != 0U &&
                           PrepareVrLensDraw(plan, vertexBindings, vertexUniforms, &lens);
    if (lensDrawn && lens.Stereo) {
        stereoUniforms = lens.StereoUniforms;
        stereoCopy = true;
    }
    if (stereoPerspective && !HiddenInVr(plan)) {
        const float difference = Fast::Vr::EyeShiftUnits(1) - Fast::Vr::EyeShiftUnits(0);
        std::memcpy(stereoUniforms.data(), vertexUniforms.data(), stereoUniforms.size());
        uint8_t* rows = stereoUniforms.data() + Fast::Extension::kPicaPackedVertexFloatOffset;
        for (uint32_t index = 0; index < 4U; ++index) {
            float w = 0.0F;
            std::memcpy(&w, rows + (index * 4U + 3U) * sizeof(float), sizeof(w));
            w += stereoColumn0[index] * difference;
            std::memcpy(rows + (index * 4U + 3U) * sizeof(float), &w, sizeof(w));
        }
        stereoCopy = true;
    }
    auto fragmentUniforms = fragmentState
        ? PackFragmentUniforms(fragmentUniformState, viewport)
        : std::array<uint8_t, Fast::Extension::kPicaPackedFragmentUniformSize>{};
    // The lens's mask writes depth over all of the disc's shape, and a solid piece the host added is all there: their
    // alpha tests kept from discarding any of it
    std::optional<int32_t> keptAlphaReference;
    if (plan.VrSolid || (lensDrawn && lens.Role != Oot3dPicaLensRole::Haze)) {
        keptAlphaReference = AlphaReferenceKeepingAll(DecodeOot3dPicaAlphaTest(fragmentUniformState.FragmentControl[1]).Compare);
        if (keptAlphaReference && fragmentState)
            std::memcpy(fragmentUniforms.data() + Fast::Extension::kPicaPackedFragmentAlphaReferenceOffset,
                        &*keptAlphaReference, sizeof(int32_t));
    }
    if (timing != nullptr) {
        const auto now = Clock::now();
        timing->UniformPackingSeconds +=
            std::chrono::duration<double>(now - phaseStart).count();
        phaseStart = now;
    }

    std::array<Oot3d::Renderer::PicaVertexBindingView, 16> bindings{};
    if (vertexBindings.size() > bindings.size()) {
        if (error != nullptr) {
            *error = "native PICA draw exceeds the 16 vertex binding limit";
        }
        return false;
    }
    size_t bindingCount = 0;
    for (const auto& binding : vertexBindings) {
      bindings[bindingCount++] = {binding.Binding, binding.ByteStride,
                                  binding.InputRate ==
                                      Oot3dPicaVertexInputRate::PerInstance,
                                  binding.ResolvedBytes()};
    }
    if (lensDrawn) {
        for (size_t index = 0; index < bindingCount; ++index) {
            if (bindings[index].Binding == 0U)
                bindings[index].Bytes = std::span<const uint8_t>(lens.Positions);
            else if (bindings[index].Binding == 1U)
                bindings[index].Bytes = std::span<const uint8_t>(lens.TextureCoordinates);
        }
    }
    std::array<Oot3d::Renderer::PicaVertexAttributeView, 16> attributes{};
    if (plan.VertexAttributes.size() > attributes.size()) {
        if (error != nullptr) {
            *error = "native PICA draw exceeds the 16 vertex attribute limit";
        }
        return false;
    }
    size_t attributeCount = 0;
    for (const auto& attribute : plan.VertexAttributes) {
        attributes[attributeCount++] = {
            attribute.Location, attribute.Binding,
            SameValueEnum<Oot3d::Renderer::PicaVertexFormat>(attribute.Format),
            attribute.ComponentCount, attribute.ByteOffset};
    }
    std::array<Oot3d::Renderer::PicaTextureView, 3> textures{};
    if (plan.Textures.size() > textures.size()) {
        if (error != nullptr) {
            *error = "native PICA draw exceeds the three texture unit limit";
        }
        return false;
    }
    size_t textureCount = 0;
    for (const auto& texture : plan.Textures) {
        if (!fragmentState) break;
        textures[textureCount++] = {
            texture.Slot, texture.State.Width, texture.State.Height,
            texture.State.Format, texture.State.Type, texture.State.WrapS,
            texture.State.WrapT, texture.State.MinLinear,
            texture.State.MagLinear, texture.State.MipLinear,
            texture.State.LodBiasRaw, texture.State.MinMipLevel,
            texture.State.MaxMipLevel, texture.State.PhysicalAddress,
            texture.ResolvedNativeBytes(), texture.NativeContentHash,
            texture.NativeContentHashAvailable,
            texture.NativeBaseLevelContentHash,
            texture.NativeBaseLevelContentHashAvailable,
            texture.CopyReferences};
    }

    Oot3d::Renderer::PicaDrawView draw;
    draw.SubmissionId = plan.SubmissionId;
    draw.RenderTargetNamespace = renderTargetNamespace;
    draw.PassedOverByGrass = plan.VrSolid;
    draw.CommandListAddress = plan.CommandListAddress;
    draw.CommandListOffsetWords = plan.CommandListOffsetWords;
    draw.CompositionDomain =
        SameValueEnum<Oot3d::Renderer::PicaCompositionDomain>(
            plan.CompositionDomain);
    draw.Composition = {
        SameValueEnum<Oot3d::Renderer::PicaCompositionLayer>(
            plan.Composition.Layer),
        SameValueEnum<Oot3d::Renderer::PicaCompositionProvenance>(
            plan.Composition.Provenance),
        plan.Composition.SourcePc,
        plan.Composition.NativeValue,
        plan.Composition.NativeProjectedShadow,
        plan.Composition.NativeActorGeometry,
        plan.Composition.NativeActorIdentity,
        plan.Composition.IsolatedLighting,
        plan.Composition.TemporalIdentity,
        Oot3dNativeGame::StaticShadowCacheEligibleActor(
            overrides != nullptr && overrides->StaticShadowActors != nullptr
                ? *overrides->StaticShadowActors
                : Oot3dNativeGame::Oot3dStaticShadowActorPolicy(),
            plan.Composition.NativeActorGeometry,
            plan.Composition.NativeActorIdentity),
        plan.Composition.ExcludeFromPresentationFxaa,
        plan.Composition.PreserveNativeUiSampling,
        plan.Composition.GrowsNoGrass,
    };
    draw.LightBinding = std::move(lightBinding);
    draw.CanonicalDescriptorSchemaVersion =
        plan.CanonicalIdentity.SchemaVersion;
    draw.CanonicalVertexProgramId =
        plan.CanonicalIdentity.VertexProgramId;
    draw.CanonicalFragmentProgramId =
        plan.CanonicalIdentity.FragmentProgramId;
    draw.CanonicalRasterStateId = plan.CanonicalIdentity.RasterStateId;
    draw.CanonicalPipelineId = plan.CanonicalIdentity.PipelineId;
    draw.CanonicalDynamicStateId = plan.CanonicalIdentity.DynamicStateId;
    draw.CanonicalFullRegisterStateId =
        plan.CanonicalIdentity.FullRegisterStateId;
    draw.VertexShaderKey = plan.VertexShader.StateKey;
    draw.FragmentShaderKey = plan.FragmentShader.StateKey;
    draw.VertexShaderSource = plan.ResolvedVertexShaderSource();
    draw.FragmentShaderSource = plan.ResolvedFragmentShaderSource();
    draw.VertexShaderSourceIdentity = plan.VertexShader.SourceIdentity;
    // Immutable title-owned family: the backend selects the effective program
    // after applying typed instrumentation, never by a scene/material identity.
    draw.VertexArtifacts = TitleVertexArtifacts();
    draw.FragmentShaderSourceIdentity =
        plan.FragmentShader.SourceIdentity;
    if (plan.VertexShader.TemporalProgram != nullptr) {
        draw.TemporalVertexProgram = {
            plan.VertexShader.TemporalProgram->Hooks,
            plan.VertexShader.TemporalProgram->PreviousRegisterState,
            plan.VertexShader.TemporalProgram->PreviousMainBody,
        };
    }
    if (Fast::Vr::RenderEye() >= 0 && PlayerHandDraw(plan) &&
        Fast::Extension::UsesPicaPerspectiveProjection(vertexUniforms))
        ExtendHandDepth(draw);
    draw.FragmentShaderHooks = plan.FragmentShader.Hooks;
    if (plan.SharedUberFragmentShaderSource != nullptr) {
        draw.UberFragmentShaderKey = plan.UberFragmentShader.StateKey;
        draw.UberFragmentShaderSource = *plan.SharedUberFragmentShaderSource;
        draw.UberFragmentShaderSourceIdentity =
            plan.UberFragmentShader.SourceIdentity;
        draw.UberFragmentShaderHooks = plan.UberFragmentShader.Hooks;
    }
    // Link's body and arms, and what he holds with them, which has to agree: the same depth, pixel by pixel
    draw.HandDepthPerPixel = Fast::Vr::RenderEye() >= 0 && LinkBodyOrArms() && PlayerHandDraw(plan) &&
        plan.State.Viewport.ZBuffering && plan.State.Viewport.DepthRange == -1.0F && plan.State.Viewport.NearPlane == 0.0F &&
        Fast::Extension::UsesPicaPerspectiveProjection(vertexUniforms);
    draw.FragmentFeatures.SurfaceColorResponse = plan.FragmentFeatures.SurfaceColorResponse;
    draw.FragmentFeatures.SchemaVersion =
        plan.FragmentFeatures.FragmentLighting.Available()
            ? Oot3d::Renderer::kPicaFragmentFeatureSchemaVersion
            : Oot3d::Renderer::kPicaFragmentFeatureLegacySchemaVersion;
    draw.FragmentFeatures.FragmentLightingEnabled =
        plan.FragmentFeatures.FragmentLightingEnabled;
    draw.FragmentFeatures.FogEnabled =
        plan.FragmentFeatures.FogEnabled;
    draw.FragmentFeatures.FogFlip = plan.FragmentFeatures.FogFlip;
    draw.FragmentFeatures.FogMode = plan.FragmentFeatures.FogMode;
    draw.FragmentFeatures.FragmentLighting =
        plan.FragmentFeatures.FragmentLighting;
    draw.VertexUniformBytes = vertexUniforms;
    if (stereoCopy) draw.StereoVertexUniformBytes = stereoUniforms;
    if (fragmentState) draw.FragmentUniformBytes = fragmentUniforms;
    draw.VertexBindings =
        std::span<const Oot3d::Renderer::PicaVertexBindingView>(
        bindings.data(), bindingCount);
    draw.VertexAttributes =
        std::span<const Oot3d::Renderer::PicaVertexAttributeView>(
            attributes.data(), attributeCount);
    draw.GeometryIdentity = plan.GeometryIdentity;
    draw.GeometryContentVersion = plan.GeometryContentVersion;
    draw.GeometryIdentityAvailable =
        plan.GeometryIdentityAvailable &&
        (overrides == nullptr || overrides->VertexBindings == nullptr) && !lensDrawn;
    const auto semantics =
        ResolveOot3dCmbVertexSemanticLocations(plan.State);
    draw.PositionAttributeLocation = semantics.Position;
    draw.TexCoord0AttributeLocation = semantics.TexCoord0;
    draw.IndexBytes = lensDrawn ? std::span<const uint8_t>(lens.Indices) : plan.ResolvedIndexBytes();
    draw.Indexed = plan.Indexed;
    draw.IndicesAre16Bit = plan.IndicesAre16Bit;
    draw.BaseVertex = plan.BaseVertex;
    draw.VertexCount = lensDrawn ? lens.IndexCount : plan.VertexCount;
    draw.Textures = std::span<const Oot3d::Renderer::PicaTextureView>(
        textures.data(), textureCount);
    if (plan.LightingLuts != nullptr) {
        draw.LightingLut.PackedEntries = plan.LightingLuts->PackedEntries;
        draw.LightingLut.ContentHash = plan.LightingLuts->ContentHash;
        draw.LightingLut.ContentHashAvailable =
            plan.LightingLuts->ContentHashAvailable;
    }
    draw.Topology = SameValueEnum<Oot3d::Renderer::PicaTopology>(
        plan.State.Topology);
    draw.CullMode = SameValueEnum<Oot3d::Renderer::NativeCullMode>(
        plan.State.CullMode);
    // First person's hands drawn on both sides: the glove is a shell open at the wrist (the arm
    // that closed it is not drawn), so from behind its inside faces fill what culling left as gaps
    // TRIAEVUM_VR_HAND_CULL=1: the game's culling, for comparison
    static const bool handCull = std::getenv("TRIAEVUM_VR_HAND_CULL") != nullptr;
    // The stall shoppers have open faces and clothing on the side hidden by
    // the counter. VR lets the player look along the row and see those backs.
    const bool stallCrowd = (plan.Composition.NativeActorIdentity >> 32U) == 0x1ADU;
    const bool tunic = PlayerTunicDraw(plan);
    if (stallCrowd || (!handCull && !tunic && PlayerHandDraw(plan) && !ShieldSurface(plan)))
        draw.CullMode = Oot3d::Renderer::NativeCullMode::KeepAll;
    else if (!tunic && MirroredHandDraw(plan))
        draw.CullMode = draw.CullMode == Oot3d::Renderer::NativeCullMode::KeepClockwise
            ? Oot3d::Renderer::NativeCullMode::KeepCounterClockwise
            : draw.CullMode == Oot3d::Renderer::NativeCullMode::KeepCounterClockwise
                ? Oot3d::Renderer::NativeCullMode::KeepClockwise
                : draw.CullMode;
    draw.ViewportX = static_cast<float>(viewport.CornerX);
    draw.ViewportY = static_cast<float>(viewport.CornerY);
    draw.ViewportWidth = viewport.HalfWidth * 2.0F;
    draw.ViewportHeight = viewport.HalfHeight * 2.0F;
    draw.UiFrameExtensionY = plan.UiFrameExtensionY;
    draw.DepthRange = viewport.DepthRange;
    draw.NearPlane = viewport.NearPlane;
    draw.WBuffering = !viewport.ZBuffering;
    draw.FramebufferFlipped = plan.State.Framebuffer.Flipped;
    draw.FramebufferWidth = plan.State.Framebuffer.Width;
    draw.FramebufferHeight = plan.State.Framebuffer.Height;
    draw.FramebufferColorPhysicalAddress =
        plan.State.Framebuffer.ColorPhysicalAddress;
    draw.FramebufferDepthPhysicalAddress =
        plan.State.Framebuffer.DepthPhysicalAddress;
    draw.FramebufferColorFormat = plan.State.Framebuffer.ColorFormat;
    draw.FramebufferDepthFormat = plan.State.Framebuffer.DepthFormat;
    draw.ScissorMode = static_cast<uint8_t>(plan.State.Scissor.Mode);
    draw.ScissorX1 = plan.State.Scissor.X1;
    draw.ScissorY1 = plan.State.Scissor.Y1;
    draw.ScissorX2 = plan.State.Scissor.X2;
    draw.ScissorY2 = plan.State.Scissor.Y2;
    draw.ColorWriteMask = plan.State.OutputMerger.ColorWriteMask;
    draw.FragmentOperationMode =
        plan.State.OutputMerger.FragmentOperationMode;
    draw.LogicOperation =
        SameValueEnum<Oot3d::Renderer::PicaLogicOperation>(
            plan.State.OutputMerger.LogicOperation);
    draw.Blend.Enabled = plan.State.OutputMerger.Blend.Enabled;
    draw.Blend.EquationRgb =
        SameValueEnum<Oot3d::Renderer::NativeBlendEquation>(
        plan.State.OutputMerger.Blend.ColorEquation);
    draw.Blend.EquationAlpha =
        SameValueEnum<Oot3d::Renderer::NativeBlendEquation>(
        plan.State.OutputMerger.Blend.AlphaEquation);
    draw.Blend.SourceRgb =
        SameValueEnum<Oot3d::Renderer::NativeBlendFactor>(
        plan.State.OutputMerger.Blend.SourceColor);
    draw.Blend.DestRgb =
        SameValueEnum<Oot3d::Renderer::NativeBlendFactor>(
        plan.State.OutputMerger.Blend.DestinationColor);
    draw.Blend.SourceAlpha =
        SameValueEnum<Oot3d::Renderer::NativeBlendFactor>(
        plan.State.OutputMerger.Blend.SourceAlpha);
    draw.Blend.DestAlpha =
        SameValueEnum<Oot3d::Renderer::NativeBlendFactor>(
        plan.State.OutputMerger.Blend.DestinationAlpha);
    std::copy(blendConstantColor.begin(), blendConstantColor.end(),
              draw.Blend.ConstantColor);
    const auto alphaTest = DecodeOot3dPicaAlphaTest(fragmentUniformState.FragmentControl[1]);
    draw.AlphaTestEnabled = alphaTest.Enabled;
    draw.AlphaCompare =
        SameValueEnum<Oot3d::Renderer::PicaCompareFunction>(alphaTest.Compare);
    draw.AlphaReference = alphaTest.Reference;
    draw.DepthTestEnabled = plan.State.OutputMerger.Depth.TestEnabled;
    draw.DepthWriteEnabled = plan.State.OutputMerger.Depth.WriteEnabled;
    draw.DepthCompare =
        SameValueEnum<Oot3d::Renderer::PicaCompareFunction>(
            plan.State.OutputMerger.Depth.Compare);
    const auto& stencil = plan.State.OutputMerger.Stencil;
    draw.Stencil.Enabled = stencil.Enabled;
    draw.Stencil.Compare =
        SameValueEnum<Oot3d::Renderer::PicaCompareFunction>(stencil.Compare);
    draw.Stencil.Reference = stencil.Reference;
    draw.Stencil.CompareMask = stencil.CompareMask;
    draw.Stencil.WriteMask = stencil.WriteMask;
    draw.Stencil.Fail =
        SameValueEnum<Oot3d::Renderer::PicaStencilAction>(stencil.Fail);
    draw.Stencil.DepthFail =
        SameValueEnum<Oot3d::Renderer::PicaStencilAction>(stencil.DepthFail);
    draw.Stencil.Pass =
        SameValueEnum<Oot3d::Renderer::PicaStencilAction>(stencil.Pass);
    if (lensDrawn) {
        // Either way round (the disc's winding is not the game's mesh's)
        draw.CullMode = Oot3d::Renderer::NativeCullMode::KeepAll;
        if (lens.Role == Oot3dPicaLensRole::Haze) {
            // Over whatever the eye shows outside the disc
            draw.DepthTestEnabled = false;
            draw.DepthWriteEnabled = false;
        } else {
            // The game's mask depth over all of the disc's shape, no colour
            draw.ColorWriteMask = 0U;
            draw.Blend.Enabled = false;
            draw.DepthTestEnabled = true;
            draw.DepthWriteEnabled = true;
            draw.DepthCompare = Oot3d::Renderer::PicaCompareFunction::Always;
        }
    }
    if (keptAlphaReference) draw.AlphaReference = static_cast<uint8_t>(std::clamp(*keptAlphaReference, 0, 255));
    // Tests: TRIAEVUM_VR_LENS_TRACE=1 - every 10 s while the lens is on, the order of the first eye's draws round
    // its draws (one picture's, by submission), with their part in it, depth and blending
    if (static const bool lensTrace = std::getenv("TRIAEVUM_VR_LENS_TRACE") != nullptr;
        lensTrace && gVrLensSubmit && (Fast::Vr::RenderEye() == 0 || Fast::Vr::RenderEye() == Fast::Vr::kRenderBothEyes)) {
        static auto armedAt = std::chrono::steady_clock::time_point{};
        static int left = 0;
        static uint64_t lastSubmission = 0U;
        const auto now = std::chrono::steady_clock::now();
        if (left == 0 && plan.Composition.NativeLens >= static_cast<uint8_t>(Oot3dPicaLensRole::RevealMask) &&
            now - armedAt > std::chrono::seconds(10)) {
            armedAt = now;
            left = 2;   // the next picture from its first draw
            lastSubmission = ~0ULL;
        }
        if (left > 0) {
            if (plan.SubmissionId < lastSubmission) {
                --left;
                if (left > 0) std::fprintf(stderr, "TRIAEVUM_VR lens trace: a picture's draws\n");
            }
            lastSubmission = plan.SubmissionId;
            if (left == 1)
                std::fprintf(stderr,
                             "TRIAEVUM_VR lens trace: #%llu lens %u ours %d actor 0x%llX layer %u pc 0x%08X persp %d "
                             "depth test %d write %d compare %u colour 0x%X blend %d alpha %d/%u/%u cull %u verts %u "
                             "tex0 %ux%u\n",
                             static_cast<unsigned long long>(plan.SubmissionId), plan.Composition.NativeLens,
                             lensDrawn ? 1 : 0, static_cast<unsigned long long>(plan.Composition.NativeActorIdentity >> 32U),
                             static_cast<unsigned>(plan.Composition.Layer), plan.Composition.SourcePc,
                             Fast::Extension::UsesPicaPerspectiveProjection(vertexUniforms) ? 1 : 0,
                             draw.DepthTestEnabled ? 1 : 0, draw.DepthWriteEnabled ? 1 : 0,
                             static_cast<unsigned>(draw.DepthCompare), static_cast<unsigned>(draw.ColorWriteMask),
                             draw.Blend.Enabled ? 1 : 0, draw.AlphaTestEnabled ? 1 : 0,
                             static_cast<unsigned>(draw.AlphaCompare), static_cast<unsigned>(draw.AlphaReference),
                             static_cast<unsigned>(draw.CullMode), draw.VertexCount,
                             plan.Textures.empty() ? 0U : static_cast<unsigned>(plan.Textures[0].State.Width),
                             plan.Textures.empty() ? 0U : static_cast<unsigned>(plan.Textures[0].State.Height));
        }
    }
    if (timing != nullptr) {
        const auto now = Clock::now();
        timing->ViewConstructionSeconds +=
            std::chrono::duration<double>(now - phaseStart).count();
        phaseStart = now;
    }
    const bool submitted = consume(draw);
    if (timing != nullptr) {
        timing->BackendSubmissionSeconds +=
            std::chrono::duration<double>(Clock::now() - phaseStart).count();
    }
    return submitted;
}

} // namespace

Oot3dPicaAlphaTest DecodeOot3dPicaAlphaTest(uint32_t alphaTestRegister) {
    return {
        (alphaTestRegister & 1U) != 0U,
        static_cast<uint8_t>((alphaTestRegister >> 4U) & 7U),
        static_cast<uint8_t>((alphaTestRegister >> 8U) & 0xFFU),
    };
}

bool SubmitOot3dPicaVulkanDrawPlan(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaVulkanDrawPlan& plan, std::string* error,
    uint64_t renderTargetNamespace,
    const Oot3dPicaVulkanDrawOverrides* overrides,
    Oot3dPicaVulkanDrawBridgeTiming* timing) {
    gVrLensSubmit = true;
    const bool submitted = WithOot3dPicaVulkanDrawView(
        plan, error, renderTargetNamespace, overrides, timing, true,
        [&](const Oot3d::Renderer::PicaDrawView& draw) {
            // Bind only during actual stereo submission, after both eye offsets, head motion
            // and reflection. Reject substitutions and unknown vertex transforms.
            if (!plan.VrMarket || Fast::Vr::RenderEye() != Fast::Vr::kRenderBothEyes ||
                Fast::Vr::RenderCinema() || !draw.GeometryIdentityAvailable ||
                // PICA modes 0 and 3 are both VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST.
                (plan.State.Topology != Oot3dPicaPrimitiveTopology::TriangleList &&
                 plan.State.Topology != Oot3dPicaPrimitiveTopology::GeometryShader) ||
                draw.IndexBytes.data() != plan.VrMarket->Indices->data() ||
                plan.VertexShader.TemporalProgram == nullptr)
                return renderingApi.SubmitPicaDraw(draw, error);
            const auto& hooks = plan.VertexShader.TemporalProgram->Hooks;
            const auto* tr = hooks.TransformProgram();
            const auto* bones = hooks.SkeletonProgram();
            const auto& state = overrides && overrides->VertexUniforms ? *overrides->VertexUniforms :
                plan.VertexShader.Uniforms;
            if (!hooks.Valid() || !hooks.Has(Fast::Renderer3ds::PicaVertexShaderSemantic::TransformProgram) ||
                !tr || !tr->Available() || tr->ProjectionFirstUniform != 0U ||
                tr->ViewFirstUniform > 93U || tr->ModelFirstUniform > 93U ||
                (bones && (bones->EnableBooleanUniform >= 16U ||
                    ((state.BooleanMask >> bones->EnableBooleanUniform) & 1U) != 0U)))
                return renderingApi.SubmitPicaDraw(draw, error);
            Fast::Vr::MarketDraw market;
            market.Mesh = plan.VrMarket.get();
            int eye = 0;
            for (auto packed : {draw.VertexUniformBytes, draw.StereoVertexUniformBytes}) {
                constexpr auto first = Fast::Extension::kPicaPackedVertexFloatOffset;
                if (packed.size() < first + 96U * 16U || !Fast::Extension::UsesPicaPerspectiveProjection(packed))
                    return renderingApi.SubmitPicaDraw(draw, error);
                auto& m = market.Eyes[eye++];
                std::memcpy(m.Projection, packed.data() + first, sizeof(m.Projection));
                std::memcpy(m.View, packed.data() + first + 16U * tr->ViewFirstUniform, sizeof(m.View));
                std::memcpy(m.Model, packed.data() + first + 16U * tr->ModelFirstUniform, sizeof(m.Model));
                if (!m.Prepare()) return renderingApi.SubmitPicaDraw(draw, error);
            }
            struct Restore {
                const Fast::Vr::MarketDraw* Prior;
                ~Restore() { Fast::Vr::PendingMarketDraw = Prior; }
            } restore{Fast::Vr::PendingMarketDraw};
            Fast::Vr::PendingMarketDraw = &market;
            return renderingApi.SubmitPicaDraw(draw, error);
        });
    gVrLensSubmit = false;
    return submitted;
}

namespace {
// A vertex attribute's raw component as the PICA reads it: the integer's value as a float, no normalising; a
// component the attribute lacks is 0 (x, y, z) or 1 (w)
float RawComponent(const uint8_t* at, Oot3dPicaVertexFormat format, uint8_t count, int component) {
    if (component >= count) return component == 3 ? 1.0F : 0.0F;
    switch (format) {
    case Oot3dPicaVertexFormat::Float: {
        float value;
        std::memcpy(&value, at + component * 4, sizeof(value));
        return value;
    }
    case Oot3dPicaVertexFormat::SignedShort: {
        int16_t value;
        std::memcpy(&value, at + component * 2, sizeof(value));
        return static_cast<float>(value);
    }
    case Oot3dPicaVertexFormat::SignedByte: return static_cast<float>(static_cast<int8_t>(at[component]));
    default: return static_cast<float>(at[component]);
    }
}

size_t FormatBytes(Oot3dPicaVertexFormat format) {
    switch (format) {
    case Oot3dPicaVertexFormat::Float: return 4U;
    case Oot3dPicaVertexFormat::SignedShort: return 2U;
    default: return 1U;
    }
}

// A per-vertex attribute of the draw (its location's), or none
struct VrAttribute {
    const uint8_t* Bytes = nullptr;
    size_t Size = 0U, Stride = 0U;
    Oot3dPicaVertexFormat Format = Oot3dPicaVertexFormat::Float;
    uint8_t Count = 0U;
    bool Read(int64_t vertex, float out[4]) const {
        const size_t at = static_cast<size_t>(vertex) * Stride;
        if (vertex < 0 || at + FormatBytes(Format) * Count > Size) return false;
        for (int k = 0; k < 4; ++k) {
            out[k] = RawComponent(Bytes + at, Format, Count, k);
            if (!std::isfinite(out[k])) return false;
        }
        return true;
    }
};
bool FindVrAttribute(const Oot3dPicaVulkanDrawPlan& plan, uint8_t location, VrAttribute* out) {
    const Oot3dPicaVulkanVertexAttribute* attribute = nullptr;
    for (const auto& candidate : plan.VertexAttributes)
        if (candidate.Location == location) attribute = &candidate;
    if (attribute == nullptr || attribute->ComponentCount == 0U || attribute->ComponentCount > 4U) return false;
    for (const auto& binding : plan.VertexBindings) {
        if (binding.Binding != attribute->Binding) continue;
        if (binding.InputRate != Oot3dPicaVertexInputRate::PerVertex || binding.ByteStride == 0U) return false;
        const auto bytes = binding.ResolvedBytes();
        if (attribute->ByteOffset > bytes.size()) return false;
        *out = {bytes.data() + attribute->ByteOffset, bytes.size() - attribute->ByteOffset, binding.ByteStride,
                attribute->Format, attribute->ComponentCount};
        return true;
    }
    return false;
}

// How a skinned draw's program places a vertex (Fast::Renderer3ds::VertexGeometry::Pose): the bone offsets are the
// bone index attribute times IndexScale; with several bones a vertex (Blended) each enabled influence's weight is
// the weight attribute times WeightScale.
struct VrSkinning {
    bool Skinned = false, Blended = false;
    uint8_t BoneRegister = 0xFFU, WeightRegister = 0xFFU;
    uint8_t Influences = 1U;   // bit i: influence i enabled
    float IndexScale = 1.0F, WeightScale = 1.0F;
};

// The boxes a draw's positions lie in, as its vertex program reads them, from the vertices its indices reach: one
// for a draw with no bones; for a skinned draw one box per bone, by the bone's palette offset, holding every
// vertex that bone moves. A blended vertex lies in the hull of its bones' placings only if its weights are not
// negative and add up to 1: a draw with any other vertex has no boxes. Kept per geometry (its identity and
// version, its indices' version, its range, the skinning's registers and scales): found once, not every picture.
// False with no known geometry identity.
struct VrBox {
    float Low[3], High[3];
};
struct VrDrawBoxes {
    bool Valid = false;
    std::vector<std::pair<uint8_t, VrBox>> Boxes;   // (bone offset, box); one, offset 0, with no bones
};
const VrDrawBoxes* VrDrawBounds(const Oot3dPicaVulkanDrawPlan& plan, uint8_t positionRegister, const VrSkinning& skin) {
    if (!plan.GeometryIdentityAvailable || (plan.Indexed && !plan.IndexContentVersionAvailable)) return nullptr;
    uint32_t indexBits = 0U, weightBits = 0U;
    std::memcpy(&indexBits, &skin.IndexScale, sizeof(indexBits));
    std::memcpy(&weightBits, &skin.WeightScale, sizeof(weightBits));
    uint64_t key = 1469598103934665603ULL;
    for (const uint64_t value : {plan.GeometryIdentity, plan.GeometryContentVersion,
                                 plan.Indexed ? plan.IndexContentVersion : uint64_t{0},
                                 static_cast<uint64_t>(plan.BaseVertex), static_cast<uint64_t>(plan.VertexCount),
                                 uint64_t{positionRegister},
                                 skin.Skinned ? (uint64_t{skin.BoneRegister} << 32U | indexBits) : uint64_t{0xFFFFFFFFFFFFU},
                                 skin.Blended ? (uint64_t{skin.WeightRegister} << 40U | uint64_t{skin.Influences} << 32U |
                                                 weightBits)
                                              : uint64_t{0}})
        key = (key ^ value) * 1099511628211ULL;
    thread_local std::unordered_map<uint64_t, VrDrawBoxes> kept;
    auto found = kept.find(key);
    if (found == kept.end()) {
        if (kept.size() > 16384U) kept.clear();
        VrDrawBoxes result;
        VrAttribute position, bones, weights;
        bool valid = plan.VertexCount != 0U && FindVrAttribute(plan, positionRegister, &position) &&
                     (!skin.Skinned || FindVrAttribute(plan, skin.BoneRegister, &bones)) &&
                     (!skin.Blended || FindVrAttribute(plan, skin.WeightRegister, &weights));
        std::array<int16_t, 96> slot;   // bone offset -> its box in result.Boxes
        slot.fill(-1);
        const auto indices = plan.ResolvedIndexBytes();
        for (size_t k = 0; k < plan.VertexCount && valid; ++k) {
            int64_t vertex = plan.BaseVertex;
            if (plan.Indexed) {
                const size_t size = plan.IndicesAre16Bit ? 2U : 1U;
                if ((k + 1U) * size > indices.size()) {
                    valid = false;
                    break;
                }
                uint16_t index = indices[k * size];
                if (plan.IndicesAre16Bit) std::memcpy(&index, indices.data() + k * 2U, 2U);
                vertex += index;
            } else {
                vertex += static_cast<int64_t>(k);
            }
            float p[4];
            if (!position.Read(vertex, p) || p[3] != 1.0F) {   // The box holds x, y and z; w must be 1
                valid = false;
                break;
            }
            // The bones this vertex is placed by (offset 0 alone with no bones)
            int offsets[4] = {0, -1, -1, -1};
            if (skin.Skinned) {
                float bone[4], weight[4] = {1.0F, 0.0F, 0.0F, 0.0F};
                if (!bones.Read(vertex, bone) || (skin.Blended && !weights.Read(vertex, weight))) {
                    valid = false;
                    break;
                }
                float sum = 0.0F;
                for (int i = 0; i < 4 && valid; ++i) {
                    offsets[i] = -1;
                    if (((skin.Influences >> i) & 1U) == 0U) continue;
                    const float w = skin.Blended ? weight[i] * skin.WeightScale : (i == 0 ? 1.0F : 0.0F);
                    if (!(w >= 0.0F)) valid = false;
                    if (!(w > 0.0F)) continue;
                    sum += w;
                    const float scaled = bone[i] * skin.IndexScale;
                    if (!(scaled >= 0.0F && scaled <= 95.0F)) valid = false;
                    else offsets[i] = static_cast<int>(scaled);
                }
                if (std::fabs(sum - 1.0F) > 1.0e-3F) valid = false;
                if (!valid) break;
            }
            for (const int offset : offsets) {
                if (offset < 0) continue;
                if (slot[static_cast<size_t>(offset)] < 0) {
                    slot[static_cast<size_t>(offset)] = static_cast<int16_t>(result.Boxes.size());
                    VrBox box;
                    for (int axis = 0; axis < 3; ++axis) box.Low[axis] = 3.0e38F, box.High[axis] = -3.0e38F;
                    result.Boxes.emplace_back(static_cast<uint8_t>(offset), box);
                }
                auto& box = result.Boxes[static_cast<size_t>(slot[static_cast<size_t>(offset)])].second;
                for (int axis = 0; axis < 3; ++axis)
                    box.Low[axis] = std::min(box.Low[axis], p[axis]), box.High[axis] = std::max(box.High[axis], p[axis]);
            }
        }
        // A draw of more bones than this is not worth testing bone by bone: it is left drawn
        result.Valid = valid && !result.Boxes.empty() && result.Boxes.size() <= 24U;
        found = kept.emplace(key, std::move(result)).first;
    }
    return found->second.Valid ? &found->second : nullptr;
}

// Tests (TRIAEVUM_VR_EYE_DRAWS): how much of a view one triangle covers, in clip space (x, y, w), clipped to w >= 1
// and to the view's square; 4 = the whole view
double VrClippedTriangleArea(const std::array<float, 4>& a, const std::array<float, 4>& b, const std::array<float, 4>& c) {
    std::array<float, 3> in[12], out[12];
    size_t count = 0U;
    const std::array<float, 4>* corners[3] = {&a, &b, &c};
    for (int i = 0; i < 3; ++i) {
        const auto& p = *corners[i];
        const auto& q = *corners[(i + 1) % 3];
        constexpr float kNear = 1.0F;
        if (p[3] >= kNear) in[count++] = {p[0], p[1], p[3]};
        if ((p[3] >= kNear) != (q[3] >= kNear)) {
            const float t = (kNear - p[3]) / (q[3] - p[3]);
            in[count++] = {p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t, kNear};
        }
    }
    for (size_t i = 0; i < count; ++i) in[i] = {in[i][0] / in[i][2], in[i][1] / in[i][2], 1.0F};
    for (int side = 0; side < 4 && count >= 3U; ++side) {
        const int axis = side / 2;
        const float sign = (side & 1) != 0 ? -1.0F : 1.0F;
        size_t kept = 0U;
        for (size_t i = 0; i < count && kept + 2U <= 12U; ++i) {
            const auto& p = in[i];
            const auto& q = in[(i + 1) % count];
            const bool pIn = sign * p[axis] <= 1.0F, qIn = sign * q[axis] <= 1.0F;
            if (pIn) out[kept++] = p;
            if (pIn != qIn) {
                const float t = (sign - p[axis]) / (q[axis] - p[axis]);
                out[kept++] = {p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t, 1.0F};
            }
        }
        count = kept;
        std::copy(out, out + kept, in);
    }
    if (count < 3U) return 0.0;
    double area = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const auto& p = in[i];
        const auto& q = in[(i + 1) % count];
        area += static_cast<double>(p[0]) * q[1] - static_cast<double>(q[0]) * p[1];
    }
    return std::fabs(area) * 0.5;
}
// The inverse of rows [R | t] (3 x 4): false when R is singular
bool InvertRows(const float m[3][4], float out[3][4]) {
    const float a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2], g = m[2][0], h = m[2][1], k = m[2][2];
    const float determinant = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g);
    if (!(std::fabs(determinant) > 1.0e-12F)) return false;
    const float r[3][3] = {{(e * k - f * h) / determinant, (c * h - b * k) / determinant, (b * f - c * e) / determinant},
                           {(f * g - d * k) / determinant, (a * k - c * g) / determinant, (c * d - a * f) / determinant},
                           {(d * h - e * g) / determinant, (b * g - a * h) / determinant, (a * e - b * d) / determinant}};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) out[i][j] = r[i][j];
        out[i][3] = -(r[i][0] * m[0][3] + r[i][1] * m[1][3] + r[i][2] * m[2][3]);
    }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            if (!std::isfinite(out[i][j])) return false;
    return true;
}

// A draw's model rows (its program's ModelFirstUniform; the picture's own uniforms when given)
bool ModelRows(const Oot3dPicaVulkanDrawPlan& plan, const Oot3dPicaVulkanDrawOverrides* overrides, float model[3][4], float view[3][4]) {
    if (plan.VertexShader.TemporalProgram == nullptr) return false;
    const auto& hooks = plan.VertexShader.TemporalProgram->Hooks;
    if (!hooks.Valid() || !hooks.Has(Fast::Renderer3ds::PicaVertexShaderSemantic::TransformProgram)) return false;
    const auto* transform = hooks.TransformProgram();
    if (transform == nullptr || !transform->Available()) return false;
    const auto& uniforms = overrides != nullptr && overrides->VertexUniforms != nullptr ? *overrides->VertexUniforms
                                                                                         : plan.VertexShader.Uniforms;
    const auto packed = PackVertexUniforms(uniforms, plan.State.Framebuffer.Flipped);
    if (!Fast::Extension::UsesPicaPerspectiveProjection(packed)) return false;
    const float* f = reinterpret_cast<const float*>(packed.data() + Fast::Extension::kPicaPackedVertexFloatOffset);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            model[i][j] = f[(transform->ModelFirstUniform + i) * 4 + j], view[i][j] = f[(transform->ViewFirstUniform + i) * 4 + j];
    return true;
}

// The picture's world (the town's frame) from the space the model rows place in (the scheduler's reference draw:
// Oot3dPicaVulkanSetVrWorldReference)
thread_local bool gVrWorldKnown = false;
thread_local float gVrWorldFromPlaced[3][4];
} // namespace

bool Oot3dPicaVulkanDrawOutsideVrView(const Oot3dPicaVulkanDrawPlan& plan,
                                      const Oot3dPicaVulkanDrawOverrides* overrides, float margin,
                                      bool* boundsKnown, uint32_t* visibleVertices, float* cover, bool* behindWall,
                                      float* nearest, float* viewBounds, Fast::Vr::DrawEyeBounds* eyeBounds) {
    if (eyeBounds != nullptr) *eyeBounds = {};
    if (nearest != nullptr) *nearest = std::numeric_limits<float>::quiet_NaN();
    if (boundsKnown != nullptr) *boundsKnown = false;
    if (behindWall != nullptr) *behindWall = false;
    if (visibleVertices != nullptr) *visibleVertices = 0U;
    if (cover != nullptr) *cover = -1.0F;
    // Tests: TRIAEVUM_VR_VIEW_CULL_WHY=1 - every 10 s, why the actors' draws that had no box to test had none
    static const bool why = std::getenv("TRIAEVUM_VR_VIEW_CULL_WHY") != nullptr;
    static uint64_t reasons[8] = {};
    static auto reasonsSince = std::chrono::steady_clock::now();
    const auto refuse = [&](int reason) {
        if (!why || !plan.Composition.NativeActorGeometry) return false;
        ++reasons[reason];
        if (std::chrono::steady_clock::now() - reasonsSince >= std::chrono::seconds(10)) {
            std::fprintf(stderr, "TRIAEVUM_VR view cull: actors' draws with no box (10 s): no transform program %llu, not a "
                                 "perspective %llu, blending not readable %llu, no skinning contract %llu, no geometry identity "
                                 "or no boxes (weights not adding up to 1, too many bones) %llu, vertices of the picture's own %llu, hands %llu\n",
                         static_cast<unsigned long long>(reasons[0]), static_cast<unsigned long long>(reasons[1]),
                         static_cast<unsigned long long>(reasons[2]), static_cast<unsigned long long>(reasons[3]),
                         static_cast<unsigned long long>(reasons[4]), static_cast<unsigned long long>(reasons[5]),
                         static_cast<unsigned long long>(reasons[6]));
            std::fill(std::begin(reasons), std::end(reasons), 0ULL);
            reasonsSince = std::chrono::steady_clock::now();
        }
        return false;
    };
    const int eye = Fast::Vr::RenderEye();
    if ((eye != 0 && eye != 1 && eye != Fast::Vr::kRenderBothEyes) || Fast::Vr::RenderCinema()) return false;
    if ((plan.VrHandSlots[0] | plan.VrHandSlots[1]) != 0U || plan.VrHandMotion >= 0 || plan.VrArms != nullptr) return refuse(6);
    if (plan.VertexShader.TemporalProgram == nullptr) return refuse(0);
    const auto& hooks = plan.VertexShader.TemporalProgram->Hooks;
    if (!hooks.Valid() || !hooks.Has(Fast::Renderer3ds::PicaVertexShaderSemantic::TransformProgram)) return refuse(0);
    const auto* transform = hooks.TransformProgram();
    if (transform == nullptr || !transform->Available() || transform->ProjectionFirstUniform != 0U) return refuse(0);
    const auto& uniforms = overrides != nullptr && overrides->VertexUniforms != nullptr ? *overrides->VertexUniforms
                                                                                         : plan.VertexShader.Uniforms;
    const auto packed = PackVertexUniforms(uniforms, plan.State.Framebuffer.Flipped);
    if (!Fast::Extension::UsesPicaPerspectiveProjection(packed)) return refuse(1);
    const float* f = reinterpret_cast<const float*>(packed.data() + Fast::Extension::kPicaPackedVertexFloatOffset);
    const auto component = [&](const Fast::Renderer3ds::PicaVertexUniformComponent& at) {
        return at.Available() ? f[at.Uniform * 4U + at.Component] : std::numeric_limits<float>::quiet_NaN();
    };
    // Bones, as the program's typed palette contract has them (Fast::Renderer3ds::VertexGeometry::Pose): a skinned
    // draw is tested bone by bone, each bone's box through its palette matrix, the position scaled first
    const auto* skeleton = hooks.SkeletonProgram();
    VrSkinning skin;
    bool& skinned = skin.Skinned;
    float positionScale = 1.0F;
    if (skeleton != nullptr) {
        const uint8_t enable = skeleton->EnableBooleanUniform;
        if (enable >= 16U) return refuse(3);
        skinned = ((uniforms.BooleanMask >> enable) & 1U) != 0U;
        if (skinned) {
            const uint8_t multiple = skeleton->MultipleInfluenceBooleanUniform;
            const auto* surface = hooks.SurfaceProgram();
            if (multiple >= 16U || surface == nullptr || !surface->SkinnedNormalsAvailable() ||
                !surface->SkinnedPositionScale.Available() || skeleton->BoneIndexInputRegister >= 16U ||
                skeleton->PaletteFirstUniform >= 96U)
                return refuse(3);
            skin.BoneRegister = skeleton->BoneIndexInputRegister;
            positionScale = component(surface->SkinnedPositionScale);
            skin.IndexScale = component(surface->BoneIndexScale);
            if (!std::isfinite(positionScale) || !std::isfinite(skin.IndexScale)) return refuse(3);
            skin.Blended = ((uniforms.BooleanMask >> multiple) & 1U) != 0U;
            if (skin.Blended) {
                // Influences 0 and 1, and 2 and 3 each while its threshold is at most the influence count
                if (skeleton->BoneWeightInputRegister >= 16U) return refuse(2);
                skin.WeightRegister = skeleton->BoneWeightInputRegister;
                skin.WeightScale = component(surface->BoneWeightScale);
                const float count = component(surface->InfluenceCount);
                if (!std::isfinite(skin.WeightScale) || !std::isfinite(count)) return refuse(2);
                const uint8_t most = std::min<uint8_t>(4U, skeleton->MaximumInfluences);
                skin.Influences = 0U;
                for (uint8_t i = 0; i < most; ++i) {
                    const float threshold = i < 2U ? 0.0F : component(surface->AdditionalInfluenceThresholds[i - 2U]);
                    if (!std::isfinite(threshold)) return refuse(2);
                    if (i < 2U || threshold <= count) skin.Influences = static_cast<uint8_t>(skin.Influences | (1U << i));
                }
            }
        }
    }
    VrDrawBoxes own;
    const VrDrawBoxes* boxes = nullptr;
    if (plan.VrBoundsAvailable && !skinned) {
        VrBox box;
        std::memcpy(box.Low, plan.VrBoundsMin, sizeof(box.Low));
        std::memcpy(box.High, plan.VrBoundsMax, sizeof(box.High));
        own.Valid = true;
        own.Boxes.emplace_back(uint8_t{0}, box);
        boxes = &own;
    } else if (overrides != nullptr && overrides->VertexBindings != nullptr) {
        return refuse(5);   // The picture has vertices of its own
    } else {
        boxes = VrDrawBounds(plan, transform->PositionInputRegister, skin);
        if (boxes == nullptr) return refuse(4);
    }
    if (boundsKnown != nullptr) *boundsKnown = true;
    // As the draw bridge makes them for the eyes (WithOot3dPicaVulkanDrawView): the projection narrowed from the
    // game's widened one, the head's motion on the view rows, each eye's offset in the projection's last column
    float narrowing = 1.0F;
    if (const auto scales = Fast::Extension::DecodePicaPerspectiveProjection(packed))
        narrowing = Fast::Vr::RenderProjectionNarrowing(scales->X, scales->Y);
    float projection[4][4], view[3][4], model[3][4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) projection[i][j] = f[i * 4 + j] * (j < 2 ? narrowing : 1.0F);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            view[i][j] = f[(transform->ViewFirstUniform + i) * 4 + j], model[i][j] = f[(transform->ModelFirstUniform + i) * 4 + j];
    if (float motion[12]; Fast::Vr::RenderHeadMotion(motion)) {
        float moved[3][4];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 4; ++j)
                moved[i][j] = motion[i * 4] * view[0][j] + motion[i * 4 + 1] * view[1][j] + motion[i * 4 + 2] * view[2][j] +
                              (j == 3 ? motion[i * 4 + 3] : 0.0F);
        std::memcpy(view, moved, sizeof(view));
    }
    float shifts[2] = {Fast::Vr::RenderEyeShiftUnits(), 0.0F};
    const int eyes = eye == Fast::Vr::kRenderBothEyes ? 2 : 1;
    if (eyes == 2) shifts[1] = shifts[0] + Fast::Vr::EyeShiftUnits(1) - Fast::Vr::EyeShiftUnits(0);
    // Every box's eight corners in clip space before the eyes' offsets
    thread_local std::vector<std::array<float, 4>> clip;
    thread_local std::vector<std::array<float, 3>> world;   // (and in the world, before the view rows)
    clip.clear();
    world.clear();
    for (const auto& [offset, box] : boxes->Boxes) {
        float placing[3][4];   // the model rows, or the bone's palette matrix (its rows past the palette's first)
        float scale = 1.0F;
        if (skinned) {
            const uint32_t first = skeleton->PaletteFirstUniform + offset;
            if (first + 3U > 96U) return false;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j) placing[i][j] = f[(first + i) * 4 + j];
            scale = positionScale;
        } else {
            std::memcpy(placing, model, sizeof(placing));
        }
        for (int c = 0; c < 8; ++c) {
            const float p[4] = {((c & 1) != 0 ? box.High[0] : box.Low[0]) * scale,
                                ((c & 2) != 0 ? box.High[1] : box.Low[1]) * scale,
                                ((c & 4) != 0 ? box.High[2] : box.Low[2]) * scale, scale};
            float w[3], v[3];
            for (int i = 0; i < 3; ++i)
                w[i] = placing[i][0] * p[0] + placing[i][1] * p[1] + placing[i][2] * p[2] + placing[i][3] * p[3];
            for (int i = 0; i < 3; ++i) v[i] = view[i][0] * w[0] + view[i][1] * w[1] + view[i][2] * w[2] + view[i][3];
            std::array<float, 4> q;
            for (int i = 0; i < 4; ++i)
                q[i] = projection[i][0] * v[0] + projection[i][1] * v[1] + projection[i][2] * v[2] + projection[i][3];
            if (!std::all_of(q.begin(), q.end(), [](float value) { return std::isfinite(value); })) return false;
            clip.push_back(q);
            world.push_back({w[0], w[1], w[2]});
        }
    }
    // A vertex the draw draws (its k-th) placed exactly as its program places it, in clip space before the eyes'
    // offsets: by the model rows for a rigid draw; for a skinned one by each enabled influence's palette matrix on the
    // scaled position, weighted (Pose::Position). False when it can't be read
    VrAttribute position, bones, weights;
    const bool readable = (visibleVertices != nullptr || cover != nullptr || nearest != nullptr) &&
                          FindVrAttribute(plan, transform->PositionInputRegister, &position) &&
                          (!skinned || FindVrAttribute(plan, skin.BoneRegister, &bones)) &&
                          (!skin.Blended || FindVrAttribute(plan, skin.WeightRegister, &weights));
    const auto indices = plan.ResolvedIndexBytes();
    const auto place = [&](size_t k, float q[4], float* eyeSpace = nullptr, float* placed = nullptr) {
        int64_t vertex = plan.BaseVertex;
        if (plan.Indexed) {
            const size_t size = plan.IndicesAre16Bit ? 2U : 1U;
            if ((k + 1U) * size > indices.size()) return false;
            uint16_t index = indices[k * size];
            if (plan.IndicesAre16Bit) std::memcpy(&index, indices.data() + k * 2U, 2U);
            vertex += index;
        } else {
            vertex += static_cast<int64_t>(k);
        }
        float p[4], bone[4] = {}, weight[4] = {1.0F, 0.0F, 0.0F, 0.0F};
        if (!position.Read(vertex, p) || (skinned && !bones.Read(vertex, bone)) ||
            (skin.Blended && !weights.Read(vertex, weight)))
            return false;
        float w[3] = {0.0F, 0.0F, 0.0F}, v[3];
        for (int influence = 0; influence < (skinned ? 4 : 1); ++influence) {
            float placing[3][4], scale = 1.0F, share = 1.0F;
            if (skinned) {
                if (((skin.Influences >> influence) & 1U) == 0U) continue;
                share = skin.Blended ? weight[influence] * skin.WeightScale : (influence == 0 ? 1.0F : 0.0F);
                if (share == 0.0F) continue;
                const float scaled = bone[influence] * skin.IndexScale;
                const uint32_t first = skeleton->PaletteFirstUniform + static_cast<uint32_t>(std::max(scaled, 0.0F));
                if (!(scaled >= 0.0F) || first + 3U > 96U) return false;
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 4; ++j) placing[i][j] = f[(first + i) * 4 + j];
                scale = positionScale;
            } else {
                std::memcpy(placing, model, sizeof(placing));
            }
            for (int i = 0; i < 3; ++i)
                w[i] += share * ((placing[i][0] * p[0] + placing[i][1] * p[1] + placing[i][2] * p[2]) * scale +
                                 placing[i][3] * p[3] * scale);
        }
        for (int i = 0; i < 3; ++i) v[i] = view[i][0] * w[0] + view[i][1] * w[1] + view[i][2] * w[2] + view[i][3];
        for (int i = 0; i < 4; ++i)
            q[i] = projection[i][0] * v[0] + projection[i][1] * v[1] + projection[i][2] * v[2] + projection[i][3];
        if (eyeSpace != nullptr) std::copy(v, v + 3, eyeSpace);
        if (placed != nullptr) std::copy(w, w + 3, placed);
        return true;
    };
    if (nearest != nullptr && readable) {
        float least = std::numeric_limits<float>::infinity();
        for (size_t k = 0; k < plan.VertexCount; ++k) {
            float q[4], v[3], w[3];
            if (!place(k, q, v, w)) continue;
            least = std::min(least, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
            if (viewBounds != nullptr)
                for (int axis = 0; axis < 3; ++axis)
                    viewBounds[axis] = std::min(viewBounds[axis], v[axis]), viewBounds[axis + 3] = std::max(viewBounds[axis + 3], v[axis]);
        }
        if (std::isfinite(least)) *nearest = least;
    }
    // Tests (TRIAEVUM_VR_EYE_DRAWS): the share of the first eye's view the draw's triangles cover, added up triangle
    // by triangle (1 = the whole view once), each clipped to the view
    // (topology 3 with no geometry program is a list, as the game's room models are drawn)
    if (cover != nullptr && readable && !plan.State.ShaderInterface.GeometryShaderEnabled) {
        thread_local std::vector<std::array<float, 4>> placed;
        thread_local std::vector<uint8_t> good;
        placed.resize(plan.VertexCount);
        good.assign(plan.VertexCount, 0U);
        for (size_t k = 0; k < plan.VertexCount; ++k) {
            float q[4];
            if (!place(k, q)) continue;
            for (int i = 0; i < 4; ++i) placed[k][i] = q[i] + projection[i][0] * shifts[0];
            good[k] = 1U;
        }
        double area = 0.0;
        const size_t n = plan.VertexCount;
        const auto add = [&](size_t i, size_t j, size_t k) {
            if (good[i] != 0U && good[j] != 0U && good[k] != 0U) area += VrClippedTriangleArea(placed[i], placed[j], placed[k]);
        };
        if (plan.State.Topology == Oot3dPicaPrimitiveTopology::TriangleList ||
            plan.State.Topology == Oot3dPicaPrimitiveTopology::GeometryShader)
            for (size_t t = 0; t + 2U < n; t += 3U) add(t, t + 1U, t + 2U);
        else if (plan.State.Topology == Oot3dPicaPrimitiveTopology::TriangleStrip)
            for (size_t t = 0; t + 2U < n; ++t) add(t, t + 1U, t + 2U);
        else
            for (size_t t = 1; t + 1U < n; ++t) add(0U, t, t + 1U);
        *cover = static_cast<float>(area / 4.0);
    }
    // Single-pass stereo's per-eye recording (TRIAEVUM_VR_EYE_CULL): each eye's rectangle round the corners, over w
    if (eyeBounds != nullptr && eyes == 2) {
        for (int e = 0; e < eyes; ++e) {
            bool valid = !clip.empty();
            float low[2] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
            float high[2] = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
            for (const auto& corner : clip) {
                const float w = corner[3] + projection[3][0] * shifts[e];
                if (!std::isfinite(w) || !(w > 1.0e-4F)) {
                    valid = false;
                    break;
                }
                for (int axis = 0; axis < 2; ++axis) {
                    const float at = (corner[static_cast<size_t>(axis)] + projection[axis][0] * shifts[e]) / w;
                    if (!std::isfinite(at)) valid = false;
                    low[axis] = std::min(low[axis], at);
                    high[axis] = std::max(high[axis], at);
                }
            }
            eyeBounds->Valid[e] = valid && std::isfinite(low[0]) && std::isfinite(low[1]) && std::isfinite(high[0]) &&
                                  std::isfinite(high[1]);
            for (int axis = 0; axis < 2; ++axis) eyeBounds->Low[e][axis] = low[axis], eyeBounds->High[e][axis] = high[axis];
        }
    }
    const float reach = 1.0F + std::max(margin, 0.0F);
    for (int e = 0; e < eyes; ++e) {
        // Outside one side's half-space for every corner (each side is a plane in clip space, the boxes' hull
        // convex), or behind the eye
        bool beyond[5] = {true, true, true, true, true};
        for (const auto& corner : clip) {
            float q[4];
            for (int i = 0; i < 4; ++i) q[i] = corner[i] + projection[i][0] * shifts[e];
            const float edge = q[3] * reach;
            beyond[0] = beyond[0] && q[0] > edge;
            beyond[1] = beyond[1] && q[0] < -edge;
            beyond[2] = beyond[2] && q[1] > edge;
            beyond[3] = beyond[3] && q[1] < -edge;
            beyond[4] = beyond[4] && q[3] <= 0.0F;
        }
        if (!(beyond[0] || beyond[1] || beyond[2] || beyond[3] || beyond[4])) {
            // In view - unless it lies wholly behind one of the Temple courtyard's walls from each eye
            // (oot3d_vr_court_wall.h): each eye placed in the world from the view rows the eyes take (the head's
            // motion on them; the eye's offset along the view's x)
            if (plan.VrCourtWalls == 0U || !gVrWorldKnown || !Oot3dNativeGame::VrCourtOcclusionOn()) return false;
            float fromView[3][4];
            if (!InvertRows(view, fromView)) return false;
            // The corners in the world: the model rows (or the palette) place them where the reference draw's model rows
            // place the world
            for (auto& corner : world) {
                const float w[3] = {corner[0], corner[1], corner[2]};
                for (int i = 0; i < 3; ++i)
                    corner[static_cast<size_t>(i)] = gVrWorldFromPlaced[i][0] * w[0] + gVrWorldFromPlaced[i][1] * w[1] +
                                                     gVrWorldFromPlaced[i][2] * w[2] + gVrWorldFromPlaced[i][3];
            }
            for (int n = 0; n < eyes; ++n) {
                // The eye: at the origin of its view, its offset along x; back through the view rows and the world's
                const float local[3] = {-shifts[n], 0.0F, 0.0F};
                float placed[3], at[3];
                for (int i = 0; i < 3; ++i)
                    placed[i] = fromView[i][0] * local[0] + fromView[i][1] * local[1] + fromView[i][2] * local[2] + fromView[i][3];
                for (int i = 0; i < 3; ++i)
                    at[i] = gVrWorldFromPlaced[i][0] * placed[0] + gVrWorldFromPlaced[i][1] * placed[1] + gVrWorldFromPlaced[i][2] * placed[2] +
                            gVrWorldFromPlaced[i][3];
                if (!std::all_of(at, at + 3, [](float value) { return std::isfinite(value); })) return false;
                // Tests: TRIAEVUM_VR_COURTYARD_TRACE=1 - now and then the eye this finds
                if (static const bool trace = std::getenv("TRIAEVUM_VR_COURTYARD_TRACE") != nullptr; trace) {
                    static auto last = std::chrono::steady_clock::now();
                    if (n == 0 && std::chrono::steady_clock::now() - last > std::chrono::seconds(5)) {
                        last = std::chrono::steady_clock::now();
                        std::fprintf(stderr, "TRIAEVUM_VR courtyard trace: an eye at %.1f %.1f %.1f (walls 0x%02X), a box corner at %.1f %.1f %.1f\n",
                                     at[0], at[1], at[2], plan.VrCourtWalls, world.empty() ? 0.0F : world[0][0],
                                     world.empty() ? 0.0F : world[0][1], world.empty() ? 0.0F : world[0][2]);
                    }
                }
                // Behind one wall, all of it (a wall's shadow is convex, two walls' need not be), from every corner of a box
                // round the eye (kEyeMargin units each way, ~0.5 m): the head may move on before the picture is shown, and
                // SpaceWarp shows it from a later pose - anywhere in the box is covered, the hidden set being convex too
                constexpr float kEyeMargin = 12.0F;
                bool hidden = false;
                for (size_t w = 0; w < Oot3dNativeGame::kVrCourtWalls.size() && !hidden; ++w) {
                    if (((plan.VrCourtWalls >> w) & 1U) == 0U) continue;
                    hidden = true;
                    for (int c = 0; c < 8 && hidden; ++c) {
                        const float from[3] = {at[0] + ((c & 1) != 0 ? kEyeMargin : -kEyeMargin), at[1] + ((c & 2) != 0 ? kEyeMargin : -kEyeMargin),
                                               at[2] + ((c & 4) != 0 ? kEyeMargin : -kEyeMargin)};
                        for (const auto& corner : world)
                            if (!Oot3dNativeGame::VrBehindCourtWall(from, corner.data(), Oot3dNativeGame::kVrCourtWalls[w])) {
                                hidden = false;
                                break;
                            }
                    }
                }
                if (!hidden) return false;
            }
            if (behindWall != nullptr) *behindWall = true;
            return true;
        }
    }
    // Tests: every vertex the draw draws, placed exactly, against each eye's view with no margin
    if (visibleVertices != nullptr && readable) {
        for (size_t k = 0; k < plan.VertexCount; ++k) {
            float q[4];
            if (!place(k, q)) continue;
            for (int e = 0; e < eyes; ++e) {
                const float x = q[0] + projection[0][0] * shifts[e], y = q[1] + projection[1][0] * shifts[e],
                            ww = q[3] + projection[3][0] * shifts[e];
                if (ww > 0.0F && std::fabs(x) <= ww && std::fabs(y) <= ww) {
                    ++*visibleVertices;
                    break;
                }
            }
        }
    }
    return true;
}

bool Oot3dPicaVulkanSetVrWorldReference(const Oot3dPicaVulkanDrawPlan& plan, const Oot3dPicaVulkanDrawOverrides* overrides) {
    float model[3][4], view[3][4];
    gVrWorldKnown = ModelRows(plan, overrides, model, view) && InvertRows(model, gVrWorldFromPlaced);
    return gVrWorldKnown;
}

void Oot3dPicaVulkanClearVrWorldReference() { gVrWorldKnown = false; }

bool Oot3dPicaVulkanDrawCameraPosition(const Oot3dPicaVulkanDrawPlan& plan, float position[3]) {
    // The point the view rows after the model rows take to the origin (a draw of the world's own vertices)
    float model[3][4], view[3][4], both[3][4], inverse[3][4];
    if (!ModelRows(plan, nullptr, model, view)) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            both[i][j] = view[i][0] * model[0][j] + view[i][1] * model[1][j] + view[i][2] * model[2][j] + (j == 3 ? view[i][3] : 0.0F);
    if (!InvertRows(both, inverse)) return false;
    for (int i = 0; i < 3; ++i) position[i] = inverse[i][3];
    return true;
}

bool Oot3dPicaVulkanDrawWashesTarget(
    const Oot3dPicaVulkanDrawPlan& plan, uint64_t renderTargetNamespace,
    const Oot3dPicaVulkanDrawOverrides* overrides) {
    if (std::any_of(plan.Textures.begin(), plan.Textures.end(),
                    [](const auto& texture) { return texture.State.Enabled; }))
        return false;
    return Oot3dPicaVulkanDrawCoversTarget(plan, renderTargetNamespace, overrides);
}

bool Oot3dPicaVulkanDrawCoversTarget(
    const Oot3dPicaVulkanDrawPlan& plan, uint64_t renderTargetNamespace,
    const Oot3dPicaVulkanDrawOverrides* overrides) {
    bool washes = false;
    std::string error;
    (void)WithOot3dPicaVulkanDrawView(
        plan, &error, renderTargetNamespace, overrides, nullptr, false,
        [&](const Oot3d::Renderer::PicaDrawView& draw) {
            const bool wholeViewport =
                draw.ViewportX <= 0.0F && draw.ViewportY <= 0.0F &&
                draw.ViewportX + draw.ViewportWidth >= static_cast<float>(draw.FramebufferWidth) &&
                draw.ViewportY + draw.ViewportHeight >= static_cast<float>(draw.FramebufferHeight);
            if (!wholeViewport ||
                draw.VertexUniformBytes.size() < Fast::Extension::kPicaPackedVertexFloatOffset)
                return true;
            uint32_t booleanUniforms = 0;
            std::memcpy(&booleanUniforms,
                        draw.VertexUniformBytes.data() + Fast::Extension::kPicaPackedVertexBooleanMaskOffset,
                        sizeof(booleanUniforms));
            washes = Fast::Renderer3ds::PicaDrawGeometryCoversViewport(
                draw, booleanUniforms,
                draw.VertexUniformBytes.subspan(Fast::Extension::kPicaPackedVertexFloatOffset));
            return true;
        });
    return washes;
}

bool PrepareOot3dPicaVulkanSequenceDraw(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaVulkanDrawPlan& plan, std::string* error,
    uint64_t renderTargetNamespace,
    const Oot3dPicaVulkanDrawOverrides* overrides) {
    // Preparation consumers inspect more than shadow alpha testing: grass
    // classifies explicit/twin sources and evaluates alpha-blended overlays.
    // Preserve the same texture identities, payloads and TEV/uniform state as
    // submission, including opaque and non-alpha-tested transparent draws.
    return WithOot3dPicaVulkanDrawView(
        plan, error, renderTargetNamespace, overrides, nullptr, true,
        [&](const Oot3d::Renderer::PicaDrawView& draw) {
            return renderingApi.PreparePicaSequenceDraw(draw, error);
        });
}

bool SubmitOot3dPicaVulkanDisplayTransfer(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaDisplayTransferSubmission& submission,
    bool present, std::string* error, uint64_t renderTargetNamespace,
    bool materializeGuest,
    Oot3d::Renderer::PicaPresentationMode presentationMode) {
    const auto& transfer = submission.Transfer;
    Oot3d::Renderer::PicaDisplayTransferView view;
    view.CompletionId = submission.CompletionId;
    view.RenderTargetNamespace = renderTargetNamespace;
    view.InputPhysicalAddress = submission.InputPhysicalAddress;
    view.OutputPhysicalAddress = submission.OutputPhysicalAddress;
    view.InputWidth = static_cast<uint16_t>(transfer.InputSize & 0xFFFFU);
    view.InputHeight = static_cast<uint16_t>(transfer.InputSize >> 16U);
    const uint16_t declaredOutputWidth =
        static_cast<uint16_t>(transfer.OutputSize & 0xFFFFU);
    const uint16_t declaredOutputHeight =
        static_cast<uint16_t>(transfer.OutputSize >> 16U);
    const uint32_t scaling = (transfer.Flags >> 24U) & 3U;
    view.OutputWidth = static_cast<uint16_t>(
        declaredOutputWidth >> (scaling != 0U ? 1U : 0U));
    view.OutputHeight = static_cast<uint16_t>(
        declaredOutputHeight >> (scaling == 2U ? 1U : 0U));
    view.Flags = transfer.Flags;
    view.TextureCopyBytes = transfer.TextureCopyBytes;
    view.AfterDrawSubmissionId = submission.AfterDrawSubmissionId;
    view.MaterializeGuest = materializeGuest;
    if (transfer.TextureCopyBytes != 0U) {
        view.OutputWidth = declaredOutputWidth;
        view.OutputHeight = declaredOutputHeight;
    }
    view.RenderTargetCapture = submission.RenderTargetCapture;
    view.Present = present;
    view.PresentationMode = presentationMode;
    return renderingApi.SubmitPicaDisplayTransfer(view, error);
}

bool ClearOot3dPicaVulkanRenderTarget(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    uint64_t renderTargetNamespace,
    uint32_t colorPhysicalAddress, std::string* error) {
    return renderingApi.ClearPicaRenderTarget(
        renderTargetNamespace, colorPhysicalAddress, error);
}

bool SubmitOot3dPicaVulkanMemoryFill(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaMemoryFillSubmission& submission,
    std::string* error, uint64_t renderTargetNamespace) {
    Oot3d::Renderer::PicaMemoryFillView view;
    view.RenderTargetNamespace = renderTargetNamespace;
    view.StartPhysicalAddress = submission.StartPhysicalAddress;
    view.EndPhysicalAddress = submission.EndPhysicalAddress;
    view.Value = submission.Value;
    view.Control = submission.Control;
    return renderingApi.SubmitPicaMemoryFill(view, error);
}

} // namespace Oot3dNativeGame
