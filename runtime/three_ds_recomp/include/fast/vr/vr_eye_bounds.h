#pragma once

#include <cstdlib>
#include <string_view>

namespace Fast::Vr {
// Single-pass stereo, per-eye recording (TRIAEVUM_VR_EYE_CULL): the draw about to be submitted as the view cull
// placed its boxes - for each eye, the least and greatest x / w and y / w of the corners in clip space (the eye's
// offset in). Valid only when every corner lies in front of that eye. The atlas then records the draw only for an
// eye whose cut part (EyeCrop 2) the rectangle reaches: the scissor keeps everything else out of that eye anyway, so
// the picture is the same. Render thread only; set before the draw's submission and cleared after it.
struct DrawEyeBounds {
    bool Valid[2] = {false, false};
    float Low[2][2] = {};    // [eye][x, y]
    float High[2][2] = {};
};
inline DrawEyeBounds& PendingDrawEyeBounds() {
    thread_local DrawEyeBounds bounds;
    return bounds;
}
// TRIAEVUM_VR_EYE_CULL: 0 off (the default), 1 on, check: nothing left out, but each eye draw that would be is
// recorded inside an occlusion query and any that writes a sample is counted (the 10 s line)
inline int EyeCullMode() {
    static const int mode = [] {
        const char* value = std::getenv("TRIAEVUM_VR_EYE_CULL");
        const std::string_view mode = value ? value : "";
        return mode == "check" ? 2 : (mode == "1" ? 1 : 0);
    }();
    return mode;
}

} // namespace Fast::Vr
