// Seed report for developers. Prints full spoilers, reads saves but never writes them.
//   vr_randomizer_report <share code>
//   vr_randomizer_report normal|mq <seed> [pool] [excluded] [starter] [extras]
//   vr_randomizer_report --saves <savedata folder> <slot 0-5>
// Rules accept decimal or 0x values. Slots 3 to 5 are Master Quest.
#include "../oot3d_vr_randomizer_report.h"
#include <cstdlib>
#include <cstring>
using namespace Oot3dA32Window::Randomizer;

int main(int argc, char** argv) {
    Layout world{false, ItemsOnly | DungeonGear | ExtraChests};
    uint32_t seed = 0;
    const Placement* stored = nullptr;
    static Files files;
    const auto number = [&](int i, uint64_t fallback) { return argc > i ? std::strtoull(argv[i], nullptr, 0) : fallback; };
    if (argc == 4 && !std::strcmp(argv[1], "--saves")) {
        const int slot = int(number(3, 6));
        files.Open(argv[2]);
        if (slot < 0 || slot >= 6 || files[slot].Broken || !files[slot].Seed) {
            std::fprintf(stderr, "No readable seed in that slot.\n");
            return 1;
        }
        const auto& file = files[slot];
        seed = file.Seed;
        world = file.Chosen(slot >= 3);
        if (world.Rules.Full()) stored = &file.Placed;
    } else if (argc >= 3 && (!std::strcmp(argv[1], "normal") || !std::strcmp(argv[1], "mq"))) {
        world = {argv[1][0] == 'm', unsigned(number(3, world.Pool)), unsigned(number(4, 0)), unsigned(number(5, 0)), number(6, 0)};
        seed = uint32_t(number(2, 0));
    } else if (argc >= 2) {
        std::string code;
        for (int i = 1; i < argc; ++i) for (const char* c = argv[i]; *c; ++c) if (*c != ' ') code += *c;
        world.Mq = code.size() > 1 && ((code[1] - '0') & 1);
        if (const char* error = ReadCode(code, seed, world)) {
            std::fprintf(stderr, "%s\n", error);
            return 1;
        }
    } else {
        std::fprintf(stderr, "Give a share code, or normal|mq and a seed, or --saves folder slot.\n");
        return 1;
    }
    const auto text = Report::Write(world, seed, stored);
    std::fputs(text.c_str(), stdout);
    return text.find("\"valid\": true") != std::string::npos ? 0 : 2;
}
