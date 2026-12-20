#pragma once

// VR: the Temple of Time courtyard's walls in the joined Market (scenes 32, 33, 34, the Market's frame) as occluders.
// Built in Blender to hide the Market square and its people from the courtyard until Link is round the corner at the
// top of the steps (the steps run west from the courtyard at z -630..-450, between the pillar at the west wall's end
// and the long building): the courtyard's west wall, the pillar, the long building's north front and the courtyard's
// south wall. Each rectangle lies inside a solid face towards the courtyard, with a margin; oot3d_vr_town.cpp checks
// at load that the edited town's faces still cover it, each scene for itself, and leaves out any that do not.
// What lies wholly behind one of them, seen from every eye, cannot be seen: it is left out of the eyes
// (oot3d_native_pica_vulkan_bridge.cpp), the town's pieces drawn as what can be seen from the courtyard
// (oot3d_vr_town.cpp) and the actors behind them no candidates for VR's wide visibility
// (oot3d_native_a32_window_setup.cpp). TRIAEVUM_VR_COURTYARD_OCCLUSION=0 turns it all off.

#include <array>
#include <cstdint>
#include <cstdlib>

namespace Oot3dNativeGame {

// A vertical rectangle in the plane x = Plane (ZAxis false) or z = Plane (true); its front, towards the eyes, on the
// side Facing points to (+1: greater x or z); Across0..Across1 along the other ground axis, Y0..Y1 high
struct VrCourtWall {
    bool ZAxis = false;
    float Plane = 0.0F, Facing = 1.0F;
    float Across0 = 0.0F, Across1 = 0.0F, Y0 = 0.0F, Y1 = 0.0F;
};
inline constexpr std::array<VrCourtWall, 6> kVrCourtWalls{{
    {false, 1116.0F, 1.0F, -2974.0F, -718.0F, 4.0F, 180.0F},    // the west wall (its face x 1116, z -2982..-710, y to 184)
    {false, 1143.0F, 1.0F, -708.0F, -666.0F, 4.0F, 220.0F},     // the pillar at its end, its east face
    {true, -712.0F, -1.0F, 1097.0F, 1139.0F, 4.0F, 220.0F},     // ... and its north face
    {true, -400.0F, -1.0F, 896.0F, 1550.0F, 4.0F, 124.0F},      // the long building's north front, west part
    {true, -424.0F, -1.0F, 1884.0F, 3436.0F, 4.0F, 296.0F},     // the courtyard's south wall
    // The street-facing wall also screens the people in the square. Test it
    // separately so the ruined version can still use the shorter wall above.
    {true, -398.0F, -1.0F, 652.0F, 1536.0F, 4.0F, 120.0F},
}};
// (the long building's east part, z -408 x 1610..1870 up to 128, is left out: ruined it is not there)

inline bool VrCourtOcclusionOn() {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_COURTYARD_OCCLUSION");
        return value == nullptr || value[0] != '0';
    }();
    return on;
}

// Whether the line from an eye in front of the rectangle to a point behind it passes through it
inline bool VrBehindCourtWall(const float eye[3], const float point[3], const VrCourtWall &wall) {
    const int axis = wall.ZAxis ? 2 : 0, across = wall.ZAxis ? 0 : 2;
    const float eyeSide = (eye[axis] - wall.Plane) * wall.Facing, pointSide = (point[axis] - wall.Plane) * wall.Facing;
    if (!(eyeSide > 0.5F) || !(pointSide < 0.0F)) return false;
    const float t = eyeSide / (eyeSide - pointSide);
    const float a = eye[across] + (point[across] - eye[across]) * t, y = eye[1] + (point[1] - eye[1]) * t;
    return a >= wall.Across0 && a <= wall.Across1 && y >= wall.Y0 && y <= wall.Y1;
}

} // namespace Oot3dNativeGame
