#pragma once

#include "fast/vr/vr_eye_bounds.h"

#include "oot3d/renderer/pica_render_backend.h"
#include "fast/renderer/pass_shader_artifact.h"
#include "oot3d_native_pica_submission.h"
#include "oot3d_native_pica_vulkan_plan.h"

#include <string>

namespace Oot3dNativeGame {
std::span<const Fast::Renderer3ds::PicaVertexArtifact> NativePicaVertexProgramFamily(bool additionalOnly = false);
// Shadow-caster and surface-lighting vertex programs derived from the family.
std::span<const Fast::Renderer::PassShaderArtifact> NativePicaTitlePassPrograms();

struct Oot3dPicaVulkanDrawBridgeTiming {
    double UniformPackingSeconds = 0.0;
    double ViewConstructionSeconds = 0.0;
    double BackendSubmissionSeconds = 0.0;
};

// PICA alpha-test register (0x104): enable bit, compare function, reference.
struct Oot3dPicaAlphaTest {
    bool Enabled = false;
    uint8_t Compare = 1U; // Always
    uint8_t Reference = 0U;
};
Oot3dPicaAlphaTest DecodeOot3dPicaAlphaTest(uint32_t alphaTestRegister);

bool SubmitOot3dPicaVulkanDrawPlan(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaVulkanDrawPlan& plan,
    std::string* error = nullptr,
    uint64_t renderTargetNamespace = 0,
    const Oot3dPicaVulkanDrawOverrides* overrides = nullptr,
    Oot3dPicaVulkanDrawBridgeTiming* timing = nullptr);

// Whether the draw is a wash of its whole colour target: no texture, a viewport
// over the whole target and primitives that cover it (a fade, a flash) - the
// renderer's own test (PicaDrawGeometryCoversViewport) on the view it would
// submit. Placed UI (a HUD element, a text box) covers part of it.
bool Oot3dPicaVulkanDrawWashesTarget(
    const Oot3dPicaVulkanDrawPlan& plan,
    uint64_t renderTargetNamespace = 0,
    const Oot3dPicaVulkanDrawOverrides* overrides = nullptr);
// The same test without the texture rule: a viewport over the whole target and primitives that
// cover it, textured or not (a wash, or a whole-screen overlay such as a transition's iris).
bool Oot3dPicaVulkanDrawCoversTarget(
    const Oot3dPicaVulkanDrawPlan& plan,
    uint64_t renderTargetNamespace = 0,
    const Oot3dPicaVulkanDrawOverrides* overrides = nullptr);

// VR: whether the eyes being drawn (Vr::RenderEye 0, 1 or both) cannot see any of the draw. The box its
// positions lie in (the plan's VrBounds, or found from its positions once per geometry and kept) goes through
// the draw's own projection, view and model rows as the eyes take them - narrowed to the eyes, the head's motion
// since the game frame, each eye's offset - and lies wholly beyond one side of the view, widened by `margin`
// (0.1: a tenth of the view's half-width more on each side), or wholly behind it. A skinned draw is tested by a
// box per bone, each through its palette matrix (blended vertices only when their weights add up to 1). Only a
// perspective draw of a known model-view-projection program; any other is seen (false).
// boundsKnown: set to whether the draw had a box to test. visibleVertices (tests: TRIAEVUM_VR_VIEW_CULL_CHECK):
// for a draw found outside, every vertex it draws is placed exactly as its program places it (rigid, or by its
// bone) and those inside an eye's view (no margin) are counted - 0 when the boxes were right. cover (tests:
// TRIAEVUM_VR_EYE_DRAWS): the share of the first eye's view its triangles cover, added up (1 = the whole view once),
// when its vertices could be placed (-1 otherwise). behindWall: a draw in view found wholly behind one of the Temple
// courtyard's walls from each eye (VrCourtWalls plans, oot3d_vr_court_wall.h) - then true is returned too.
// nearest (tests): how far the draw's nearest vertex is from the eyes (their middle, game units), its vertices placed
// as above; NaN when they could not be placed. viewBounds (tests): those vertices' lowest x, y, z then highest, from
// the eyes (the view's axes: x right, y up, z back; game units).
bool Oot3dPicaVulkanDrawOutsideVrView(const Oot3dPicaVulkanDrawPlan& plan,
                                      const Oot3dPicaVulkanDrawOverrides* overrides, float margin,
                                      bool* boundsKnown = nullptr, uint32_t* visibleVertices = nullptr,
                                      float* cover = nullptr, bool* behindWall = nullptr, float* nearest = nullptr,
                                      float* viewBounds = nullptr, Fast::Vr::DrawEyeBounds* eyeBounds = nullptr);

// VR: where the draw's own view rows put the camera, in the world (the town code: which side of the Temple courtyard's
// wall the game's camera is on). False when the draw has no known view rows.
bool Oot3dPicaVulkanDrawCameraPosition(const Oot3dPicaVulkanDrawPlan& plan, float position[3]);
// VR: the draw whose model rows place the world (the town's frame) in this picture (a town piece: its vertices are the
// world's), for the courtyard walls' test in Oot3dPicaVulkanDrawOutsideVrView on this thread; cleared after the picture
bool Oot3dPicaVulkanSetVrWorldReference(const Oot3dPicaVulkanDrawPlan& plan, const Oot3dPicaVulkanDrawOverrides* overrides);
void Oot3dPicaVulkanClearVrWorldReference();

// Hands a draw of the published sequence to the backend ahead of execution
// (vertex side; fragment uniforms and textures too when the alpha test is
// enabled or the backend asks for them); the draw is still submitted later
// in native order.
bool PrepareOot3dPicaVulkanSequenceDraw(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaVulkanDrawPlan& plan,
    std::string* error = nullptr,
    uint64_t renderTargetNamespace = 0,
    const Oot3dPicaVulkanDrawOverrides* overrides = nullptr);

bool SubmitOot3dPicaVulkanDisplayTransfer(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaDisplayTransferSubmission& transfer,
    bool present,
    std::string* error = nullptr,
    uint64_t renderTargetNamespace = 0,
    bool materializeGuest = false,
    Oot3d::Renderer::PicaPresentationMode presentationMode =
        Oot3d::Renderer::PicaPresentationMode::Replace);

bool ClearOot3dPicaVulkanRenderTarget(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    uint64_t renderTargetNamespace,
    uint32_t colorPhysicalAddress, std::string* error = nullptr);

bool SubmitOot3dPicaVulkanMemoryFill(
    Oot3d::Renderer::PicaRenderBackend& renderingApi,
    const Oot3dPicaMemoryFillSubmission& fill,
    std::string* error = nullptr,
    uint64_t renderTargetNamespace = 0);

} // namespace Oot3dNativeGame
