// The eyes' fragment program taken per pixel under foveation (fast/renderer3ds/pica_spirv_shading_rate.h):
// the shape of what the change makes of a compiled module. (That the result is valid SPIR-V, and what it
// looks like disassembled, was checked with spirv-val and spirv-dis on this module and its unoptimised form.)
#include "fast/renderer3ds/pica_spirv_shading_rate.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
// glslc -O --target-env=vulkan1.1 of a fragment shader with the PICA programs' own level choice
// (pica_texture_lod: dFdx and dFdy of the scaled coordinates) and one more derivative, dFdy of a float.
constexpr uint32_t kModule[] = {
    0x07230203U, 0x00010300U, 0x000D000AU, 0x00000099U, 0x00000000U, 0x00020011U, 0x00000001U, 0x00020011U, 0x00000032U, 0x0006000BU,
    0x00000001U, 0x4C534C47U, 0x6474732EU, 0x3035342EU, 0x00000000U, 0x0003000EU, 0x00000000U, 0x00000001U, 0x0008000FU, 0x00000004U,
    0x00000004U, 0x6E69616DU, 0x00000000U, 0x0000004FU, 0x0000005CU, 0x0000005EU, 0x00030010U, 0x00000004U, 0x00000007U, 0x00040047U,
    0x0000003BU, 0x00000022U, 0x00000000U, 0x00040047U, 0x0000003BU, 0x00000021U, 0x00000001U, 0x00040047U, 0x0000004FU, 0x0000001EU,
    0x00000000U, 0x00040047U, 0x0000005CU, 0x0000001EU, 0x00000000U, 0x00040047U, 0x0000005EU, 0x0000001EU, 0x00000001U, 0x00020013U,
    0x00000002U, 0x00030021U, 0x00000003U, 0x00000002U, 0x00030016U, 0x00000006U, 0x00000020U, 0x00040017U, 0x00000007U, 0x00000006U,
    0x00000002U, 0x00040017U, 0x0000000EU, 0x00000006U, 0x00000004U, 0x00040015U, 0x00000021U, 0x00000020U, 0x00000000U, 0x0004002BU,
    0x00000021U, 0x00000022U, 0x00000000U, 0x0004002BU, 0x00000006U, 0x0000002AU, 0x00000000U, 0x00020014U, 0x0000002BU, 0x0004002BU,
    0x00000006U, 0x00000033U, 0xC3000000U, 0x00090019U, 0x00000038U, 0x00000006U, 0x00000001U, 0x00000000U, 0x00000000U, 0x00000000U,
    0x00000001U, 0x00000000U, 0x0003001BU, 0x00000039U, 0x00000038U, 0x00040020U, 0x0000003AU, 0x00000000U, 0x00000039U, 0x0004003BU,
    0x0000003AU, 0x0000003BU, 0x00000000U, 0x00040015U, 0x0000003DU, 0x00000020U, 0x00000001U, 0x0004002BU, 0x0000003DU, 0x0000003EU,
    0x00000000U, 0x00040017U, 0x00000040U, 0x0000003DU, 0x00000002U, 0x00040020U, 0x0000004EU, 0x00000001U, 0x0000000EU, 0x0004003BU,
    0x0000004EU, 0x0000004FU, 0x00000001U, 0x0004002BU, 0x00000021U, 0x00000050U, 0x00000003U, 0x00040020U, 0x00000051U, 0x00000001U,
    0x00000006U, 0x0004002BU, 0x00000006U, 0x00000057U, 0x3F000000U, 0x00040020U, 0x0000005BU, 0x00000003U, 0x0000000EU, 0x0004003BU,
    0x0000005BU, 0x0000005CU, 0x00000003U, 0x00040020U, 0x0000005DU, 0x00000001U, 0x00000007U, 0x0004003BU, 0x0000005DU, 0x0000005EU,
    0x00000001U, 0x00050036U, 0x00000002U, 0x00000004U, 0x00000000U, 0x00000003U, 0x000200F8U, 0x00000005U, 0x00050041U, 0x00000051U,
    0x00000052U, 0x0000004FU, 0x00000050U, 0x0004003DU, 0x00000006U, 0x00000053U, 0x00000052U, 0x000400D0U, 0x00000006U, 0x00000054U,
    0x00000053U, 0x00050041U, 0x00000051U, 0x00000055U, 0x0000004FU, 0x00000022U, 0x0004003DU, 0x00000006U, 0x00000056U, 0x00000055U,
    0x000500BAU, 0x0000002BU, 0x00000058U, 0x00000056U, 0x00000057U, 0x000300F7U, 0x0000005AU, 0x00000000U, 0x000400FAU, 0x00000058U,
    0x00000059U, 0x00000067U, 0x000200F8U, 0x00000059U, 0x0004003DU, 0x00000007U, 0x00000060U, 0x0000005EU, 0x0004003DU, 0x00000039U,
    0x0000006FU, 0x0000003BU, 0x00040064U, 0x00000038U, 0x00000070U, 0x0000006FU, 0x00050067U, 0x00000040U, 0x00000071U, 0x00000070U,
    0x0000003EU, 0x0004006FU, 0x00000007U, 0x00000072U, 0x00000071U, 0x00050085U, 0x00000007U, 0x00000081U, 0x00000060U, 0x00000072U,
    0x000400CFU, 0x00000007U, 0x00000083U, 0x00000081U, 0x0006000CU, 0x00000007U, 0x00000084U, 0x00000001U, 0x00000004U, 0x00000083U,
    0x000400D0U, 0x00000007U, 0x00000086U, 0x00000081U, 0x0006000CU, 0x00000007U, 0x00000087U, 0x00000001U, 0x00000004U, 0x00000086U,
    0x0007000CU, 0x00000007U, 0x00000088U, 0x00000001U, 0x00000028U, 0x00000084U, 0x00000087U, 0x00050051U, 0x00000006U, 0x0000008AU,
    0x00000088U, 0x00000000U, 0x00050051U, 0x00000006U, 0x0000008CU, 0x00000088U, 0x00000001U, 0x0007000CU, 0x00000006U, 0x0000008DU,
    0x00000001U, 0x00000028U, 0x0000008AU, 0x0000008CU, 0x000500BAU, 0x0000002BU, 0x0000008FU, 0x0000008DU, 0x0000002AU, 0x000300F7U,
    0x00000094U, 0x00000000U, 0x000400FAU, 0x0000008FU, 0x00000090U, 0x00000093U, 0x000200F8U, 0x00000090U, 0x0006000CU, 0x00000006U,
    0x00000092U, 0x00000001U, 0x0000001EU, 0x0000008DU, 0x000200F9U, 0x00000094U, 0x000200F8U, 0x00000093U, 0x000200F9U, 0x00000094U,
    0x000200F8U, 0x00000094U, 0x000700F5U, 0x00000006U, 0x00000098U, 0x00000092U, 0x00000090U, 0x00000033U, 0x00000093U, 0x00070058U,
    0x0000000EU, 0x00000078U, 0x0000006FU, 0x00000060U, 0x00000002U, 0x00000098U, 0x0004003DU, 0x0000000EU, 0x00000062U, 0x0000004FU,
    0x00070050U, 0x0000000EU, 0x00000065U, 0x00000054U, 0x00000054U, 0x00000054U, 0x00000054U, 0x0008000CU, 0x0000000EU, 0x00000066U,
    0x00000001U, 0x00000032U, 0x00000078U, 0x00000062U, 0x00000065U, 0x0003003EU, 0x0000005CU, 0x00000066U, 0x000200F9U, 0x0000005AU,
    0x000200F8U, 0x00000067U, 0x0004003DU, 0x0000000EU, 0x00000068U, 0x0000004FU, 0x0003003EU, 0x0000005CU, 0x00000068U, 0x000200F9U,
    0x0000005AU, 0x000200F8U, 0x0000005AU, 0x000100FDU, 0x00010038U,
};

struct Counts {
    uint32_t Derivatives = 0, Scaled = 0, RateCapability = 0, RateBuiltIn = 0, Flat = 0, Extensions = 0;
    uint32_t EntryPointWords = 0, Bound = 0;
};

Counts Count(const std::vector<uint32_t>& module) {
    Counts counts;
    counts.Bound = module[3];
    uint32_t previousOpcode = 0, previousResult = 0;
    for (size_t at = 5; at < module.size();) {
        const uint32_t count = module[at] >> 16U, opcode = module[at] & 0xFFFFU;
        if (count == 0 || at + count > module.size()) throw std::runtime_error("a broken instruction stream");
        const bool derivative = opcode == 207 || opcode == 208;
        counts.Derivatives += derivative ? 1U : 0U;
        // OpVectorTimesScalar 142 or OpFMul 133 of the derivative just taken
        if ((opcode == 142 || opcode == 133) && (previousOpcode == 207 || previousOpcode == 208) && module[at + 3] == previousResult)
            ++counts.Scaled;
        counts.RateCapability += opcode == 17 && module[at + 1] == 4422 ? 1U : 0U;
        counts.RateBuiltIn += opcode == 71 && count == 4 && module[at + 2] == 11 && module[at + 3] == 4444 ? 1U : 0U;
        counts.Flat += opcode == 71 && count == 3 && module[at + 2] == 14 ? 1U : 0U;
        counts.Extensions += opcode == 10 ? 1U : 0U;
        if (opcode == 15) counts.EntryPointWords = count;
        previousOpcode = opcode;
        previousResult = count >= 3 ? module[at + 2] : 0;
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
        using Fast::Renderer3ds::ScalePicaSpirvDerivativesByShadingRate;
        const std::vector<uint32_t> module(std::begin(kModule), std::end(kModule));
        const auto before = Count(module);
        Require(before.Derivatives == 3 && before.Scaled == 0 && before.RateCapability == 0, "the test module: three plain derivatives");
        const auto changed = ScalePicaSpirvDerivativesByShadingRate(module);
        const auto after = Count(changed);
        Require(changed != module, "a module with derivatives is changed");
        Require(after.Derivatives == 3 && after.Scaled == 3, "every derivative is followed by its scaling");
        Require(after.RateCapability == 1 && after.Extensions == before.Extensions + 1, "the shading rate's capability and extension");
        Require(after.RateBuiltIn == 1 && after.Flat == before.Flat + 1, "the built-in, flat");
        Require(after.EntryPointWords == before.EntryPointWords + 1, "the built-in in the entry point's interface");
        Require(after.Bound > before.Bound, "new ids above the old bound");
        // Once only: a module that reads the rate already is left as it is
        Require(ScalePicaSpirvDerivativesByShadingRate(changed) == changed, "done once");
        // Deterministic: the draw and the pipelines made ahead of play must ask the driver for the same bytes
        Require(ScalePicaSpirvDerivativesByShadingRate(module) == changed, "the same module every time");
        // Nothing to do, nothing done; and what is not a module is returned as it is
        std::vector<uint32_t> plain(module.begin(), module.begin() + 5);
        Require(ScalePicaSpirvDerivativesByShadingRate(plain) == plain, "no instructions: unchanged");
        const std::vector<uint32_t> junk{1, 2, 3, 4, 5, 6, 7};
        Require(ScalePicaSpirvDerivativesByShadingRate(junk) == junk, "not SPIR-V: unchanged");
        std::vector<uint32_t> cut(module);
        cut.push_back((4U << 16U) | 61U);   // An instruction of four words with only its first
        Require(ScalePicaSpirvDerivativesByShadingRate(cut) == cut, "a cut-off module: unchanged");
        std::cout << "pica_spirv_shading_rate_tests: ok\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "pica_spirv_shading_rate_tests: FAILED: " << exception.what() << '\n';
        return 1;
    }
}
