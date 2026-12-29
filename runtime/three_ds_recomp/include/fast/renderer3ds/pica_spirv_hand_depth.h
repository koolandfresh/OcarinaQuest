#pragma once
// VR first person: the depth of what is close to the eyes, in the compiled program.
//
// The hands' vertex program keeps the scene's depth, z = w - 7, down to where it meets z = 0.2 (w - 1.5), and takes
// that below it. The two meet in a bend (w about 8.4). Between a triangle's corners the depth is a straight line,
// which cuts across the bend: the middle of a long triangle comes out deeper than it is, and what lies under it shows
// through. The hands' triangles are short; the forearms' and the body's are not. For those the fragment program writes
// the depth itself:
//
//     gl_FragDepth = max(1.0 - 7.0 * gl_FragCoord.w, 0.2 - 0.3 * gl_FragCoord.w);
//
// Written into the generated GLSL, that would make every such program another source, which neither the shipped shader
// pack nor the shipped pipeline recipes know: each would be compiled in play. So the compiled module is changed
// instead, as for foveation (pica_spirv_shading_rate.h): the source, its identity, the pack's module and the recipes
// stay what they are, and the pipelines made ahead of play include this form of them.
// Tests: tests/pica_spirv_hand_depth_tests.cpp.
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace Fast::Renderer3ds {

// The hands' vertex program, told by the two constants of its near depth (0.2 and 1.5), which no program of the game has
[[nodiscard]] inline bool IsPicaHandVertexSpirv(std::span<const uint32_t> spirv) {
    enum : uint32_t { kOpConstant = 43, kOpFunction = 54 };
    if (spirv.size() < 5U || spirv[0] != 0x07230203U) return false;
    bool slope = false, start = false;
    for (size_t at = 5U; at < spirv.size();) {
        const uint32_t count = spirv[at] >> 16U, opcode = spirv[at] & 0xFFFFU;
        if (count == 0U || at + count > spirv.size() || opcode == kOpFunction) break;
        if (opcode == kOpConstant && count == 4U) {
            slope = slope || spirv[at + 3U] == 0x3E4CCCCDU;
            start = start || spirv[at + 3U] == 0x3FC00000U;
        }
        at += count;
    }
    return slope && start;
}

// The module with that line at the end of its main function; as it is where it writes a depth of its own already, or
// is not a fragment program of the expected form.
[[nodiscard]] inline std::vector<uint32_t> WritePicaSpirvHandDepth(std::span<const uint32_t> spirv) {
    enum : uint32_t {
        kOpExtInstImport = 11, kOpExtInst = 12, kOpMemoryModel = 14, kOpEntryPoint = 15, kOpExecutionMode = 16,
        kOpTypeFloat = 22, kOpTypeVector = 23, kOpTypePointer = 32, kOpConstant = 43, kOpFunction = 54,
        kOpFunctionEnd = 56, kOpVariable = 59, kOpLoad = 61, kOpDecorate = 71, kOpCompositeExtract = 81,
        kOpStore = 62, kOpFSub = 131, kOpFMul = 133, kOpReturn = 253,
        kExecutionModelFragment = 4, kExecutionModeDepthReplacing = 12, kStorageClassInput = 1, kStorageClassOutput = 3,
        kDecorationBuiltIn = 11, kBuiltInFragCoord = 15, kBuiltInFragDepth = 22, kFMax = 40,
    };
    const std::vector<uint32_t> unchanged(spirv.begin(), spirv.end());
    if (spirv.size() < 5U || spirv[0] != 0x07230203U) return unchanged;
    size_t entryPoint = 0U, memoryModel = 0U, firstDeclaration = 0U, firstFunction = 0U;
    uint32_t mainFunction = 0U, entryPoints = 0U, floatType = 0U, vector4 = 0U, inputVector4 = 0U, outputFloat = 0U;
    uint32_t extended = 0U, fragCoord = 0U;
    for (size_t at = 5U; at < spirv.size();) {
        const uint32_t count = spirv[at] >> 16U, opcode = spirv[at] & 0xFFFFU;
        if (count == 0U || at + count > spirv.size()) return unchanged;
        if (firstFunction == 0U) {
            if (opcode == kOpExtInstImport && count >= 3U &&
                std::strncmp(reinterpret_cast<const char*>(&spirv[at + 2U]), "GLSL.std.450", (count - 2U) * 4U) == 0)
                extended = spirv[at + 1U];
            if (opcode == kOpMemoryModel) memoryModel = at;
            if (opcode == kOpEntryPoint && count >= 4U) {
                ++entryPoints;
                if (spirv[at + 1U] == kExecutionModelFragment) entryPoint = at, mainFunction = spirv[at + 2U];
            }
            if (opcode == kOpDecorate && count >= 4U && spirv[at + 2U] == kDecorationBuiltIn) {
                if (spirv[at + 3U] == kBuiltInFragDepth) return unchanged;
                if (spirv[at + 3U] == kBuiltInFragCoord) fragCoord = spirv[at + 1U];
            }
            // Types 19..39, constants 41..52, a global variable, an undefined value: the declarations
            const bool declaration = (opcode >= 19U && opcode <= 39U) || (opcode >= 41U && opcode <= 52U) ||
                                     opcode == kOpVariable || opcode == 1U;
            if (declaration && firstDeclaration == 0U) firstDeclaration = at;
            if (opcode == kOpTypeFloat && count >= 3U && spirv[at + 2U] == 32U) floatType = spirv[at + 1U];
            if (opcode == kOpTypeVector && count >= 4U && floatType != 0U && spirv[at + 2U] == floatType && spirv[at + 3U] == 4U)
                vector4 = spirv[at + 1U];
            if (opcode == kOpTypePointer && count >= 4U) {
                if (spirv[at + 2U] == kStorageClassInput && vector4 != 0U && spirv[at + 3U] == vector4)
                    inputVector4 = spirv[at + 1U];
                if (spirv[at + 2U] == kStorageClassOutput && floatType != 0U && spirv[at + 3U] == floatType)
                    outputFloat = spirv[at + 1U];
            }
            if (opcode == kOpFunction) firstFunction = at;
        }
        at += count;
    }
    if (entryPoint == 0U || entryPoints != 1U || memoryModel == 0U || firstDeclaration == 0U || firstFunction == 0U ||
        floatType == 0U)
        return unchanged;

    uint32_t bound = spirv[3];
    const auto fresh = [&bound] { return bound++; };
    const bool makeExtended = extended == 0U, makeVector4 = vector4 == 0U, makeFragCoord = fragCoord == 0U;
    const bool makeInput = makeFragCoord && inputVector4 == 0U, makeOutput = outputFloat == 0U;
    if (makeExtended) extended = fresh();
    if (makeVector4) vector4 = fresh();
    if (makeInput) inputVector4 = fresh();
    if (makeOutput) outputFloat = fresh();
    if (makeFragCoord) fragCoord = fresh();
    const uint32_t fragDepth = fresh(), one = fresh(), seven = fresh(), front = fresh(), slope = fresh();
    const auto word = [](uint32_t count, uint32_t opcode) { return (count << 16U) | opcode; };

    std::vector<uint32_t> out;
    out.reserve(spirv.size() + 128U);
    out.insert(out.end(), spirv.begin(), spirv.begin() + 5);
    bool inMain = false;
    for (size_t at = 5U; at < spirv.size();) {
        const uint32_t count = spirv[at] >> 16U, opcode = spirv[at] & 0xFFFFU;
        if (at == memoryModel && makeExtended)
            out.insert(out.end(), {word(6U, kOpExtInstImport), extended, 0x4C534C47U, 0x6474732EU, 0x3035342EU, 0U});
        if (at == firstDeclaration) {   // The end of the annotations
            out.insert(out.end(), {word(4U, kOpDecorate), fragDepth, kDecorationBuiltIn, kBuiltInFragDepth});
            if (makeFragCoord) out.insert(out.end(), {word(4U, kOpDecorate), fragCoord, kDecorationBuiltIn, kBuiltInFragCoord});
        }
        if (at == firstFunction) {      // The end of the declarations
            if (makeVector4) out.insert(out.end(), {word(4U, kOpTypeVector), vector4, floatType, 4U});
            if (makeInput) out.insert(out.end(), {word(4U, kOpTypePointer), inputVector4, kStorageClassInput, vector4});
            if (makeOutput) out.insert(out.end(), {word(4U, kOpTypePointer), outputFloat, kStorageClassOutput, floatType});
            if (makeFragCoord) out.insert(out.end(), {word(4U, kOpVariable), inputVector4, fragCoord, kStorageClassInput});
            out.insert(out.end(), {word(4U, kOpVariable), outputFloat, fragDepth, kStorageClassOutput});
            out.insert(out.end(), {word(4U, kOpConstant), floatType, one, 0x3F800000U});      // 1.0
            out.insert(out.end(), {word(4U, kOpConstant), floatType, seven, 0x40E00000U});    // 7.0
            out.insert(out.end(), {word(4U, kOpConstant), floatType, front, 0x3E4CCCCDU});     // 0.2
            out.insert(out.end(), {word(4U, kOpConstant), floatType, slope, 0x3E99999AU});    // 0.3
        }
        if (at == entryPoint) {         // The built-ins join the entry point's interface
            out.push_back(word(count + (makeFragCoord ? 2U : 1U), kOpEntryPoint));
            out.insert(out.end(), spirv.begin() + at + 1, spirv.begin() + at + count);
            out.push_back(fragDepth);
            if (makeFragCoord) out.push_back(fragCoord);
            out.insert(out.end(), {word(3U, kOpExecutionMode), mainFunction, kExecutionModeDepthReplacing});
            at += count;
            continue;
        }
        if (opcode == kOpFunction) inMain = spirv[at + 2U] == mainFunction;
        else if (opcode == kOpFunctionEnd) inMain = false;
        else if (opcode == kOpReturn && inMain) {
            const uint32_t position = fresh(), w = fresh(), sceneW = fresh(), scene = fresh(), nearW = fresh();
            const uint32_t close = fresh(), depth = fresh();
            out.insert(out.end(), {word(4U, kOpLoad), vector4, position, fragCoord});
            out.insert(out.end(), {word(5U, kOpCompositeExtract), floatType, w, position, 3U});
            out.insert(out.end(), {word(5U, kOpFMul), floatType, sceneW, seven, w});
            out.insert(out.end(), {word(5U, kOpFSub), floatType, scene, one, sceneW});
            out.insert(out.end(), {word(5U, kOpFMul), floatType, nearW, slope, w});
            out.insert(out.end(), {word(5U, kOpFSub), floatType, close, front, nearW});
            out.insert(out.end(), {word(7U, kOpExtInst), floatType, depth, extended, kFMax, scene, close});
            out.insert(out.end(), {word(3U, kOpStore), fragDepth, depth});
        }
        out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + count);
        at += count;
    }
    out[3] = bound;
    return out;
}

} // namespace Fast::Renderer3ds
