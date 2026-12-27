#pragma once

// VR first person: where a character's head is, from its own model. The point the game looks at is a fixed height above
// many characters' feet, now in the face, now in the hair or over it; what belongs just above a head needs its real top.

#include "recomp/a32_runtime.h"

#include <cstdint>
#include <optional>

namespace Oot3dA32Window {

struct VrActorHead {
    float Middle[3] = {};             // In the world, the game's units
    float Bottom = 0.0F, Top = 0.0F;  // Heights in the world: the chin or the longest hair, and the top of the hair or hat
};

// The actor's head as its skeleton was last posed. Nothing for an actor without a skeleton, or when its model does not
// read as one with a head.
[[nodiscard]] std::optional<VrActorHead> ReadVrActorHead(oot3d::recomp::a32::MemoryBus &memory, uint32_t actor);

} // namespace Oot3dA32Window
