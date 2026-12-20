#pragma once

#include "oot3d_vr_fishing_motion.h"

namespace Oot3dA32Window::Fishing {
// All access is on the game thread. Only a current owner callback identifies a
// paid pond game. Fish and the aquarium also use actor FE.
struct Session {
    uint32_t owner = 0, play = 0, player = 0;
    bool active = false, preserveRod = false, child = false, hooked = false, ready = false;
    int phase = -1;
    float buttonLift = 0;
    Gestures gestures;
};
inline Session session;
inline bool Active() { return session.active; }
inline void Interrupt() { session.gestures.Clear(); session.buttonLift = 0; }
} // namespace Oot3dA32Window::Fishing
