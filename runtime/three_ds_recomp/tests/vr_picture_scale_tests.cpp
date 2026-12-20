// Dynamic resolution's judgement (fast/vr/vr_picture_scale.h) against a GPU whose pictures cost
// whole x (0.4 + 0.6 scale^2) - not the 0.5 the judgement assumes - and whose measurements arrive three
// pictures after a level was chosen (the pictures in flight).
#include "fast/vr/vr_picture_scale.h"

#include <cstdio>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace Fast::Vr;

struct World {
    PictureScaleControl Control;
    std::deque<int> InFlight{0, 0, 0};
    float Fixed = 0.4F;
    int Changes = 0, Last = 0, Deepest = 0;

    void Picture(float wholeMs, float budgetMs, int floor, bool hold = false) {
        InFlight.push_back(Control.Level());
        const int drawn = InFlight.front();
        InFlight.pop_front();
        const float scale = kPictureScales[drawn];
        Control.Sample(wholeMs * (Fixed + (1.0F - Fixed) * scale * scale), drawn, budgetMs, floor, hold);
        if (Control.Level() != Last) ++Changes, Last = Control.Level();
        Deepest = std::max(Deepest, Control.Level());
    }
    void Run(int pictures, float wholeMs, float budgetMs, int floor, bool hold = false) {
        for (int picture = 0; picture < pictures; ++picture) Picture(wholeMs, budgetMs, floor, hold);
    }
    [[nodiscard]] float BusyNow(float wholeMs) const {
        const float scale = kPictureScales[Control.Level()];
        return wholeMs * (Fixed + (1.0F - Fixed) * scale * scale);
    }
};

void Require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
} // namespace

int main() {
    try {
        const float budget = 16.8F;   // 45 pictures a second on 90 Hz: (22.2 - 2) / 1.2
        const int deepest = kPictureScaleCount - 1;
        Require(PictureScaleControl::FloorLevel(0.85F) == 3 && PictureScaleControl::FloorLevel(0.75F) == 5 &&
                PictureScaleControl::FloorLevel(1.0F) == 0, "the floor's level from its scale");
        // Quest 120 Hz with SpaceWarp. Ignore single hitches and late results from the old scale.
        {
            PictureScaleControl control;
            constexpr float sixty = 12.22F;
            const auto enter = [&](float ms, int level, bool hold = false) {
                control.Sample(ms, level, sixty, 3, hold, true);
            };
            for (int i = 0; i < 5; ++i) {
                enter(30, 0);
                enter(30, 0);
                if (i == 0) enter(8, 0);
                if (i == 1) enter(100, 0);
                if (i == 2) enter(30, -1);
                if (i == 3) enter(30, 0, true);
                if (i == 4) enter(0, 0);
            }
            Require(control.Level() == 0, "arrival spikes ignored");
            for (int i = 0; i < 3; ++i) enter(18, 0);
            Require(control.Level() == 2, "sustained arrival pressure drops two levels");
            for (int i = 0; i < 4; ++i) enter(20, 0);
            Require(control.Level() == 2, "old in-flight pictures cannot trigger another drop");
            for (int i = 0; i < 3; ++i) enter(12.4F, 2);
            Require(control.Level() == 3, "mild overload drops one level");
            for (int i = 0; i < 60; ++i) enter(24, 3);
            Require(control.Level() == 3, "user floor respected");
            for (int i = 0; i < 90; ++i) enter(5, 3);
            Require(control.Level() == 3, "no upward steps during arrival");
            for (int i = 0; i < 180; ++i) control.Sample(5, control.Level(), sixty, 3, false);
            Require(control.Level() == 0, "normal recovery after arrival");
        }
        // 1. Room to spare: whole, and it stays whole
        {
            World world;
            world.Run(500, 14.0F, budget, deepest);
            Require(world.Control.Level() == 0 && world.Changes == 0, "14 ms of 16.8: whole");
        }
        // 2. A heavier place: down to the level that fits, in a few steps, and no further; back up when
        //    the place is light again
        {
            World world;
            world.Run(200, 14.0F, budget, deepest);
            world.Run(400, 19.0F, budget, deepest);
            std::printf("19 ms whole against 16.8: scale %.2f after %d changes, %.1f ms a picture\n",
                        kPictureScales[world.Control.Level()], world.Changes, world.BusyNow(19.0F));
            Require(world.Control.Level() >= 2 && world.Control.Level() <= 4, "19 ms: a level or three down");
            Require(world.BusyNow(19.0F) <= 0.97F * budget, "19 ms: the picture fits its time again");
            Require(world.Changes <= 4, "19 ms: settled in a few steps");
            const int settled = world.Control.Level();
            world.Run(900, 19.0F, budget, deepest);
            Require(world.Control.Level() == settled, "19 ms: it stays where it settled");
            // Up needs clear room - under 0.84 of the budget, 14.1 ms, at the next level: 14 ms whole is on
            // that line and may stay a level down; 13 ms is whole again
            world.Run(900, 13.0F, budget, deepest);
            Require(world.Control.Level() == 0, "13 ms: whole again");
        }
        // 3. More than the floor can give: at the floor, never under it (the picture rate is even pacing's)
        {
            World world;
            world.Run(600, 26.0F, budget, 3);
            Require(world.Control.Level() == 3 && world.Deepest == 3, "26 ms: at the floor of 0.85");
        }
        // 4. A stall or a scene change is not the steady cost
        {
            World world;
            world.Run(200, 40.0F, budget, deepest, true);
            Require(world.Control.Level() == 0, "held: nothing changes");
        }
        // 5. A sudden heavy picture: two levels at once, within a few pictures
        {
            World world;
            world.Run(200, 14.0F, budget, deepest);
            world.Run(6, 26.0F, budget, deepest);
            Require(world.Control.Level() >= 2, "26 ms at once: two levels down within six pictures");
        }
        // 6. On the line (the model is wrong about the fixed share, the measurements are late): a minute
        //    of pictures must not swing
        {
            World world;
            world.Run(200, 14.0F, budget, deepest);
            const int before = world.Changes;
            world.Run(2700, 17.6F, budget, deepest);
            std::printf("17.6 ms whole for a minute: scale %.2f, %d changes\n", kPictureScales[world.Control.Level()],
                        world.Changes - before);
            Require(world.Changes - before <= 6, "on the line: no swinging");
        }
        // 7. The floor raised while playing: the level follows
        {
            World world;
            world.Run(600, 26.0F, budget, deepest);
            Require(world.Control.Level() == deepest, "26 ms: the deepest level");
            world.Run(2, 26.0F, budget, 2);
            Require(world.Control.Level() == 2, "a floor of 0.90 now: 0.90");
        }
        // 8. The Quest's own share (0.5) at 60 a second, the floor 0.85: from the floor, a
        //    lighter place climbs as far as it has room for - 9.0 ms at 0.85 up to 0.95 (whole would be
        //    10.45), 9.6 ms up to 0.90 (with a share of 0.3 it would stay at 0.85: a level up looks dearer
        //    than it is) - and Hyrule Field's load (10.1 ms at 0.85) stays at the floor
        {
            const float sixty = 12.2F;   // (16.7 - 2) / 1.2
            const auto settled = [&](float wholeMs) {
                World world;
                world.Fixed = 0.5F;
                world.Run(300, 16.0F, sixty, 3);
                Require(world.Control.Level() == 3, "16 ms whole at 60 a second: at the floor");
                world.Run(900, wholeMs, sixty, 3);
                return world.Control.Level();
            };
            const int light = settled(10.45F), close = settled(11.15F), field = settled(11.73F);
            std::printf("at 0.85: 9.0 ms -> %.2f, 9.6 ms -> %.2f, 10.1 ms -> %.2f\n", kPictureScales[light],
                        kPictureScales[close], kPictureScales[field]);
            Require(light == 1, "9.0 ms at the floor: up to 0.95, not whole");
            Require(close == 2, "9.6 ms at the floor: up to 0.90");
            Require(field == 3, "Hyrule Field's load: at the floor");
        }
        std::cout << "vr_picture_scale_tests: ok\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "vr_picture_scale_tests: FAILED: " << exception.what() << '\n';
        return 1;
    }
}
