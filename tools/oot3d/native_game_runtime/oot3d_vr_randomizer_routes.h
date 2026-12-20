#pragma once

#include <array>
#include <bitset>
#include <cstddef>

namespace Oot3dA32Window::Randomizer {

// Preflight for proposed starts and paired interiors. Input links represent only
// travel possible with the initial inventory. A successful check is necessary
// but does not prove that the seed's locations and rewards can all be reached.
template<std::size_t Regions, std::size_t Doors>
struct Routes {
    using Set = std::bitset<Regions>;
    struct Age {
        std::array<Set, Regions> paths{};
        Set refills, timePasses;
        std::size_t start, saveWarp;
    };
    std::array<Age, 2> ages;
    std::size_t temple;
    // Outside door i leads to room enter[i]. Each room must exit via the same
    // outside door. Age-locked exteriors can be inaccessible in one age.
    std::array<std::size_t, Doors> outside, inside, enter, exit;
    std::array<Set, 2> forbidden;

    bool Safe() const {
        if (temple >= Regions) return false;
        for (std::size_t i = 0; i < Doors; ++i) {
            if (outside[i] >= Regions || inside[i] >= Regions ||
                enter[i] >= Doors || exit[enter[i]] != i) return false;
        }
        for (std::size_t a = 0; a < ages.size(); ++a) {
            const auto& age = ages[a];
            auto links = age.paths;
            for (std::size_t i = 0; i < Doors; ++i) {
                links[outside[i]].set(inside[enter[i]]);
                links[inside[enter[i]]].set(outside[i]);
            }
            // Check fresh start, reload and emergence after changing age
            // independently so one good start cannot mask a trapped reload.
            for (auto source : {age.start, age.saveWarp, temple}) {
                if (source >= Regions) return false;
                Set reached, previous;
                reached.set(source);
                do {
                    previous = reached;
                    for (std::size_t i = 0; i < Regions; ++i)
                        if (reached.test(i)) reached |= links[i];
                } while (previous != reached);
                if ((reached & forbidden[a]).any() || !reached.test(temple) ||
                    (reached & age.timePasses).none() || (reached & age.refills).none()) return false;
            }
        }
        return true;
    }
};
} // namespace Oot3dA32Window::Randomizer
