// VR leaves out the Sheikah Stones (oot3d_vr_sheikah_stones.h)
#include "oot3d_vr_sheikah_stones.h"
#include "oot3d_vr_randomizer.h"

#include "fast/vr/vr_head.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Oot3dA32Window {
namespace {

constexpr uint16_t kSheikahStoneActor = 0x01D9U;   // InitVars 0x526438: init 0x24BD08, draw 0x2817CC
constexpr uint32_t kPlayScene = 0x104U;            // play + : the scene number (s16)
constexpr uint32_t kActorEntrySize = 0x10U;        // id, position, rotation (s16 x 3 each), params

// Placed only by the room actor lists (no code spawns actor 0x1D9): Kokiri Forest room 0 (scene 85) by Link's
// house, the Temple of Time room 1 (scene 67), in every setup of each
bool KeepStones() {
    const char *keep = std::getenv("TRIAEVUM_VR_SHEIKAH_STONES");
    return keep != nullptr && std::strcmp(keep, "0") != 0;
}

} // namespace

std::vector<uint32_t> VrSheikahStoneHooks() {
    if (!Fast::Vr::Requested()) return {};
    if (KeepStones()) {
        std::fprintf(stderr, "TRIAEVUM_VR sheikah stones: kept (TRIAEVUM_VR_SHEIKAH_STONES)\n");
        if (!Randomizer::Enabled) return {};
    }
    return {kSceneCommandActorList};
}

// The command's count byte (+1) and list offset (+4, from the file's start): the stones' entries dropped and the
// rest moved down in order, the count lowered. The file is read afresh each time the room loads, so the change
// lasts only while it is loaded, and a second pass finds nothing to remove.
void ApplyVrSheikahStones(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if (pc != kSceneCommandActorList || (Randomizer::Enabled && KeepStones())) return;
    const uint32_t file = state.r[0], play = state.r[1], command = state.r[2];
    uint8_t count = 0U;
    uint32_t offset = 0U;
    uint16_t scene = 0xFFFFU;
    if (!memory.Read8(command + 1U, &count) || !memory.Read32(command + 4U, &offset)) return;
    (void)memory.Read16(play + kPlayScene, &scene);
    const uint32_t list = file + offset;
    uint32_t kept = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        const uint32_t entry = list + i * kActorEntrySize;
        uint16_t id = 0U;
        if (!memory.Read16(entry, &id)) return;
        if (id == kSheikahStoneActor) {
            int16_t x = 0, y = 0, z = 0;
            (void)memory.Read16(entry + 2U, reinterpret_cast<uint16_t *>(&x));
            (void)memory.Read16(entry + 4U, reinterpret_cast<uint16_t *>(&y));
            (void)memory.Read16(entry + 6U, reinterpret_cast<uint16_t *>(&z));
            std::fprintf(stderr,
                         "TRIAEVUM_VR sheikah stones: scene %d: the Sheikah Stone (actor 0x1D9, entry %u of %u) at "
                         "(%d, %d, %d) not spawned\n",
                         static_cast<int16_t>(scene), i, count, x, y, z);
            continue;
        }
        if (kept != i) {
            for (uint32_t b = 0U; b < kActorEntrySize; b += 2U) {
                uint16_t half = 0U;
                if (!memory.Read16(entry + b, &half) || !memory.Write16(list + kept * kActorEntrySize + b, half)) return;
            }
        }
        ++kept;
    }
    if (kept != count) (void)memory.Write8(command + 1U, static_cast<uint8_t>(kept));
}

} // namespace Oot3dA32Window
