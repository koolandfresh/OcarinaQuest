#pragma once
#include <algorithm>
#include <cstdint>

namespace Oot3dA32Window::SlowMotion {
// Only accessed on the title thread. The compositor receives just the haze.
struct Clock {
    bool active = false;
    unsigned phase = 0;
    float haze = 0;
    int64_t last = 0, charge = 0, beat = 0;
    bool echo = false;
    struct Change {
        unsigned cost = 0;
        float pulse = 0;
    };

    Change Update(int64_t now, bool allowed, bool pressed, unsigned magic) {
        if (!allowed || !magic || now < last || (active && now - last > 1000)) {
            *this = {};
            return {};
        }
        const float step = std::min(1.0F, float(now - last) / 200.0F);
        last = now;
        if (pressed) {
            active = !active;
            phase = 0;
            if (active) {
                charge = beat = now;
                echo = false;
            }
        }
        Change change;
        if (active && now >= charge) {
            change.cost = std::min(magic, unsigned((now - charge) / 250 + 1));
            charge += 250 * change.cost;
            if (change.cost == magic)
                active = false;
        }
        if (active && now >= beat) {
            change.pulse = echo ? 0.17F : 0.34F;
            beat = now + (echo ? 660 : 140);
            echo = !echo;
        }
        haze = std::clamp(haze + (active ? step : -step), 0.0F, 1.0F);
        return change;
    }
    void BeginTick() { phase = active ? (phase + 1) % 4 : 0; }
    bool Hold(unsigned category, uint32_t flags) const {
        // BG, NPC, enemy, boss and hostile misc actors. Never gate the player,
        // carried equipment, doors, switches or the title's input/render clocks.
        return active && phase &&
               (category == 1 || category == 4 || category == 5 || category == 9 || (category == 7 && (flags & 4U)));
    }
};
inline Clock world;
} // namespace Oot3dA32Window::SlowMotion
