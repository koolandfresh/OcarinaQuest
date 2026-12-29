// The hands' depth written per pixel (fast/renderer3ds/pica_spirv_hand_depth.h): the shape of what the change makes of
// a compiled module.
#include "fast/renderer3ds/pica_spirv_hand_depth.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
constexpr uint32_t Op(uint32_t count, uint32_t opcode) { return (count << 16U) | opcode; }

// A fragment program that writes one colour and has neither gl_FragCoord nor the extended instructions
std::vector<uint32_t> Fragment() {
    return {
        0x07230203U, 0x00010300U, 0U, 11U, 0U,
        Op(2, 17), 1U,                                          // Shader
        Op(3, 14), 0U, 1U,                                      // Logical, GLSL450
        Op(6, 15), 4U, 1U, 0x6E69616DU, 0U, 2U,                 // Fragment "main": the colour
        Op(3, 16), 1U, 7U,                                      // OriginUpperLeft
        Op(4, 71), 2U, 30U, 0U,                                 // The colour's location
        Op(2, 19), 3U,                                          // void
        Op(3, 33), 4U, 3U,                                      // void main()
        Op(3, 22), 5U, 32U,                                     // float
        Op(4, 23), 6U, 5U, 4U,                                  // vec4
        Op(4, 32), 7U, 3U, 6U,                                  // Output vec4*
        Op(4, 59), 7U, 2U, 3U,                                  // The colour
        Op(4, 43), 5U, 8U, 0x3F800000U,                         // 1.0
        Op(7, 44), 6U, 9U, 8U, 8U, 8U, 8U,
        Op(5, 54), 3U, 1U, 0U, 4U,
        Op(2, 248), 10U,
        Op(3, 62), 2U, 9U,
        Op(1, 253),
        Op(1, 56),
    };
}

std::vector<uint32_t> Vertex(uint32_t first, uint32_t second) {
    return {0x07230203U, 0x00010300U, 0U, 4U, 0U, Op(3, 22), 1U, 32U,
            Op(4, 43), 1U, 2U, first, Op(4, 43), 1U, 3U, second};
}

struct Counts {
    uint32_t DepthReplacing = 0, FragDepth = 0, FragCoord = 0, Imports = 0, Stores = 0, EntryPointWords = 0;
    bool StoreBeforeReturn = false;
};

Counts Count(const std::vector<uint32_t>& module) {
    Counts counts;
    uint32_t previous = 0;
    for (size_t at = 5; at < module.size();) {
        const uint32_t count = module[at] >> 16U, opcode = module[at] & 0xFFFFU;
        if (count == 0 || at + count > module.size()) throw std::runtime_error("a broken instruction stream");
        counts.DepthReplacing += opcode == 16 && module[at + 2] == 12 ? 1U : 0U;
        counts.FragDepth += opcode == 71 && count == 4 && module[at + 2] == 11 && module[at + 3] == 22 ? 1U : 0U;
        counts.FragCoord += opcode == 71 && count == 4 && module[at + 2] == 11 && module[at + 3] == 15 ? 1U : 0U;
        counts.Imports += opcode == 11 ? 1U : 0U;
        counts.Stores += opcode == 62 ? 1U : 0U;
        if (opcode == 15) counts.EntryPointWords = count;
        if (opcode == 253) counts.StoreBeforeReturn = previous == 62;
        previous = opcode;
        at += count;
    }
    return counts;
}

void Require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
} // namespace

int main() {
    try {
        using Fast::Renderer3ds::IsPicaHandVertexSpirv;
        using Fast::Renderer3ds::WritePicaSpirvHandDepth;
        const auto module = Fragment();
        const auto changed = WritePicaSpirvHandDepth(module);
        const auto before = Count(module), after = Count(changed);
        Require(changed != module, "a fragment program is changed");
        Require(after.DepthReplacing == 1 && after.FragDepth == 1, "it says that it writes the depth, and has the built-in");
        Require(after.FragCoord == 1 && after.Imports == 1, "what it lacks for it is added");
        Require(after.EntryPointWords == before.EntryPointWords + 2, "both built-ins in the entry point's interface");
        Require(after.Stores == before.Stores + 1 && after.StoreBeforeReturn, "the depth is written last");
        Require(changed[3] > module[3], "new ids above the old bound");
        // Once only, and the same bytes every time: the draw and the pipelines made ahead of play ask for the same
        Require(WritePicaSpirvHandDepth(changed) == changed, "done once");
        Require(WritePicaSpirvHandDepth(module) == changed, "the same module every time");
        // What is not such a program is returned as it is
        const std::vector<uint32_t> junk{1, 2, 3, 4, 5, 6, 7};
        Require(WritePicaSpirvHandDepth(junk) == junk, "not SPIR-V: unchanged");
        auto cut = module;
        cut.push_back(Op(4, 61));
        Require(WritePicaSpirvHandDepth(cut) == cut, "a cut-off module: unchanged");
        // The hands' vertex program has both constants of its near depth
        Require(IsPicaHandVertexSpirv(Vertex(0x3E4CCCCDU, 0x3FC00000U)), "0.2 and 1.5: the hands'");
        Require(!IsPicaHandVertexSpirv(Vertex(0x3E4CCCCDU, 0x3F800000U)), "0.2 alone: another");
        Require(!IsPicaHandVertexSpirv(junk), "not SPIR-V: another");
        std::cout << "pica_spirv_hand_depth_tests: ok\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "pica_spirv_hand_depth_tests: FAILED: " << exception.what() << '\n';
        return 1;
    }
}
