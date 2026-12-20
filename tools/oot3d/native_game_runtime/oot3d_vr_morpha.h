#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

namespace Oot3dA32Window::Morpha {

inline constexpr uint16_t Arena = 22;

// Boss_Mo passes a projected tip to the sound manager. Only substitute the
// matching live tentacle's world tip, before the mixer applies the VR view.
template<class Read>
uint32_t SoundPosition(uint32_t play, uint32_t follows, uint32_t fallback, Read read) {
    if (follows <= 0x1068U) return fallback;
    const uint32_t tent = follows - 0x1068U;
    if ((tent == read(play + 0x7F68U) || tent == read(play + 0x7F6CU)) &&
        (read(tent) & 0xFFFFFFU) == 0x0900C4U)
        return tent + 0xFA8U;
    return fallback;
}

// Same rim and four islands as the native core floor check, without padding.
inline bool Dry(float x, float z) {
    x = std::abs(x);
    z = std::abs(z);
    return x >= 450 || z >= 450 || (std::abs(x - 180) < 90 && std::abs(z - 180) < 90);
}

struct Pull {
    uint32_t core = 0;
    int remaining = 0;
    float x = 0, z = 0;

    // Called once per core simulation tick, before the game decrements timers.
    template<class Bus>
    void Update(Bus &memory, uint32_t actor, uint32_t play) {
        uint16_t scene, action, cutscene, timer, damage, cooldown;
        uint8_t hp;
        uint32_t flags;
        if (!actor || !play || !memory.Read16(play + 0x104, &scene) || scene != Arena ||
            !memory.Read16(actor + 0x1B0, &action) || action != 5 ||
            !memory.Read16(actor + 0xFB8, &cutscene) || cutscene ||
            !memory.Read8(actor + 0xB7, &hp) || !hp ||
            !memory.Read16(actor + 0x1B6, &damage) || damage ||
            !memory.Read16(actor + 0x1B8, &cooldown) ||
            !memory.Read16(actor + 0x1D6, &timer) || !timer ||
            !memory.Read32(actor + 4, &flags)) {
            *this = {};
            return;
        }
        // The Hookshot branch at 11FBC4 sets 45/15. Sword recoil uses 38
        // and the damage flash timer. Never renew a hold on another hit.
        if (actor != core) {
            *this = {};
            if (timer != 45 || cooldown != 15) return;
            core = actor;
        }
        if (remaining && (timer != 1 || (flags & 0x2000U))) {
            *this = {};
            return;
        }
        if (flags & 0x2000U) return;
        uint32_t px, py, pz;
        if (!memory.Read32(actor + 0x28, &px) || !memory.Read32(actor + 0x2C, &py) ||
            !memory.Read32(actor + 0x30, &pz) || std::bit_cast<float>(py) != 10.0F ||
            !Dry(std::bit_cast<float>(px), std::bit_cast<float>(pz))) {
            if (remaining) *this = {};
            return;
        }
        if (!remaining) {
            remaining = 90; // Three seconds at the 30 Hz gameplay rate.
            x = std::bit_cast<float>(px);
            z = std::bit_cast<float>(pz);
        }
        // Hold the bounce, leaving the native collider and hit cooldown live.
        memory.Write16(actor + 0x1D6, 2);
        memory.Write16(actor + 0x1D8, 3);
        memory.Write32(actor + 0x64, std::bit_cast<uint32_t>(-0.01F));
        memory.Write32(actor + 0x6C, 0);
        if (remaining > 15) {
            // Refresh the native blue filter at full strength. It decays on
            // its own as soon as the warning shake or a hit takes over.
            memory.Write32(actor + 0x11C, 0x001F0008U);
            memory.Write16(actor + 0x11A, 8);
        } else {
            const float offset = remaining == 1 ? 0.0F : (remaining & 2) ? 1.5F : -1.5F;
            const float dx = Dry(x + offset, z) ? x + offset : x;
            const float dz = Dry(dx, z - offset) ? z - offset : z;
            memory.Write32(actor + 0x28, std::bit_cast<uint32_t>(dx));
            memory.Write32(actor + 0x30, std::bit_cast<uint32_t>(dz));
        }
        if (!--remaining) *this = {};
    }
};

} // namespace Oot3dA32Window::Morpha
