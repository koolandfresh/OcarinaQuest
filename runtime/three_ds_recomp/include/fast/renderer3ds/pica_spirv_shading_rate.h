#pragma once
// VR foveation, in the compiled program: a fragment shader's screen-space derivatives taken per pixel.
//
// A foveated eye is drawn at coarser fragment shading rates away from its centre, and a coarse
// fragment's derivatives span its 2 or 4 pixels a side. The PICA fragment programs choose each texture's
// level themselves from such derivatives (pica_texture_lod), so a coarse fragment sampled a level or two
// coarser: a ring at the rate map's edges on textures whose levels differ (Lake Hylia's water, the
// writing on Ganon's Tower's pillar). Writing the shading rate into the generated GLSL would make
// every fragment program another source: none would be in the game's shipped shader pack (each
// compiled on the device at first sight), and none would match the shipped pipeline recipes
// (so nothing could be made ahead of play with foveation on).
//
// So the compiled module is changed instead, and only the eyes' own programs: the source,
// its identity, the pack's module and the recipes stay what they are without foveation. Every OpDPdx /
// OpDPdy (and their Fine and Coarse forms) is followed by a multiplication by 1 / the fragment's width /
// height in pixels, read from the ShadingRateKHR built-in:
//
//     delta = max(abs(dFdx(scaled)) / span.x, abs(dFdy(scaled)) / span.y)      (as GLSL would have it)
//     delta = max(abs(dFdx(scaled) * (1 / span.x)), abs(dFdy(scaled) * (1 / span.y)))   (this)
//
// the same values exactly (spans are 1, 2 or 4). A program's other derivatives (a procedural texture's
// footprint, a surface's tangent frame) become per pixel as well, which is what they mean. A module
// without derivatives is returned as it is. OpFwidth and the samplers' own implicit levels are left.
// Tests: tests/pica_spirv_shading_rate_tests.cpp.
#include <cstdint>
#include <span>
#include <vector>

namespace Fast::Renderer3ds {

[[nodiscard]] inline std::vector<uint32_t> ScalePicaSpirvDerivativesByShadingRate(std::span<const uint32_t> spirv) {
    enum : uint32_t {
        kOpExtension = 10, kOpEntryPoint = 15, kOpCapability = 17, kOpTypeInt = 21, kOpTypeFloat = 22, kOpTypeVector = 23,
        kOpTypePointer = 32, kOpConstant = 43, kOpFunction = 54, kOpFunctionEnd = 56, kOpVariable = 59, kOpLoad = 61,
        kOpDecorate = 71, kOpConvertSToF = 111, kOpConvertUToF = 112, kOpFMul = 133, kOpFDiv = 136,
        kOpVectorTimesScalar = 142, kOpShiftRightLogical = 194, kOpShiftLeftLogical = 196, kOpBitwiseAnd = 199,
        kOpDPdx = 207, kOpDPdy = 208, kOpDPdxFine = 210, kOpDPdyFine = 211, kOpDPdxCoarse = 213, kOpDPdyCoarse = 214,
        kOpLabel = 248, kOpLine = 8, kOpNoLine = 317,
        kExecutionModelFragment = 4, kStorageClassInput = 1, kDecorationFlat = 14, kDecorationBuiltIn = 11,
        kBuiltInShadingRate = 4444, kCapabilityFragmentShadingRate = 4422,
    };
    const std::vector<uint32_t> unchanged(spirv.begin(), spirv.end());
    if (spirv.size() < 5U || spirv[0] != 0x07230203U) return unchanged;
    const auto derivativeAxis = [](uint32_t opcode) {   // 0: along x, 1: along y, -1: not a derivative
        return opcode == kOpDPdx || opcode == kOpDPdxFine || opcode == kOpDPdxCoarse ? 0
             : opcode == kOpDPdy || opcode == kOpDPdyFine || opcode == kOpDPdyCoarse ? 1 : -1;
    };
    // The module's sections and the types this needs
    size_t afterCapabilities = 5U, entryPoint = 0U, firstDeclaration = 0U, firstFunction = 0U;
    uint32_t floatType = 0U, signedInt = 0U, unsignedInt = 0U;
    std::vector<uint32_t> floatVectors;   // Vector types of the 32-bit float
    bool derivatives = false, alreadyReadsRate = false;
    for (size_t at = 5U; at < spirv.size();) {
        const uint32_t count = spirv[at] >> 16U, opcode = spirv[at] & 0xFFFFU;
        if (count == 0U || at + count > spirv.size()) return unchanged;
        if (firstFunction == 0U) {
            if (opcode == kOpCapability) {
                afterCapabilities = at + count;
                alreadyReadsRate = alreadyReadsRate || (count >= 2U && spirv[at + 1U] == kCapabilityFragmentShadingRate);
            }
            if (opcode == kOpEntryPoint && count >= 4U && spirv[at + 1U] == kExecutionModelFragment && entryPoint == 0U)
                entryPoint = at;
            // Types 19..39, constants 41..52, a global variable, an undefined value: the declarations
            const bool declaration = (opcode >= 19U && opcode <= 39U) || (opcode >= 41U && opcode <= 52U) ||
                                     opcode == kOpVariable || opcode == 1U;
            if (declaration && firstDeclaration == 0U) firstDeclaration = at;
            if (opcode == kOpTypeFloat && count >= 3U && spirv[at + 2U] == 32U) floatType = spirv[at + 1U];
            if (opcode == kOpTypeInt && count >= 4U && spirv[at + 2U] == 32U)
                (spirv[at + 3U] != 0U ? signedInt : unsignedInt) = spirv[at + 1U];
            if (opcode == kOpTypeVector && count >= 4U && floatType != 0U && spirv[at + 2U] == floatType)
                floatVectors.push_back(spirv[at + 1U]);
            if (opcode == kOpFunction) firstFunction = at;
        } else if (derivativeAxis(opcode) >= 0 && count == 4U) {
            derivatives = true;
        }
        at += count;
    }
    // A module that already reads the rate was generated with it: left as it is
    if (!derivatives || alreadyReadsRate || entryPoint == 0U || firstDeclaration == 0U || firstFunction == 0U || floatType == 0U)
        return unchanged;

    uint32_t bound = spirv[3];
    const auto fresh = [&bound] { return bound++; };
    const bool makeInt = signedInt == 0U && unsignedInt == 0U;
    const bool isSigned = signedInt != 0U || makeInt;
    const uint32_t intType = signedInt != 0U ? signedInt : unsignedInt != 0U ? unsignedInt : fresh();
    const uint32_t pointerType = fresh(), rateVariable = fresh();
    const uint32_t one = fresh(), two = fresh(), three = fresh(), floatOne = fresh();
    const auto word = [](uint32_t count, uint32_t opcode) { return (count << 16U) | opcode; };

    std::vector<uint32_t> out;
    out.reserve(spirv.size() + 96U);
    out.insert(out.end(), spirv.begin(), spirv.begin() + 5);
    uint32_t invX = 0U, invY = 0U;       // This function's 1 / the fragment's width and height
    bool inFunction = false, functionScales = false, awaitingFirstBlock = false, preambleDue = false;
    for (size_t at = 5U; at < spirv.size();) {
        const uint32_t count = spirv[at] >> 16U, opcode = spirv[at] & 0xFFFFU;
        if (at == afterCapabilities) {
            out.push_back(word(2U, kOpCapability));
            out.push_back(kCapabilityFragmentShadingRate);
            // OpExtension "SPV_KHR_fragment_shading_rate"
            static constexpr char kName[] = "SPV_KHR_fragment_shading_rate";
            const uint32_t nameWords = static_cast<uint32_t>(sizeof(kName) + 3U) / 4U;
            out.push_back(word(1U + nameWords, kOpExtension));
            for (uint32_t index = 0U; index < nameWords; ++index) {
                uint32_t packed = 0U;
                for (uint32_t byte = 0U; byte < 4U; ++byte)
                    if (index * 4U + byte < sizeof(kName))
                        packed |= static_cast<uint32_t>(static_cast<unsigned char>(kName[index * 4U + byte])) << (8U * byte);
                out.push_back(packed);
            }
        }
        if (at == firstDeclaration) {   // The end of the annotations
            out.insert(out.end(), {word(4U, kOpDecorate), rateVariable, kDecorationBuiltIn, kBuiltInShadingRate});
            out.insert(out.end(), {word(3U, kOpDecorate), rateVariable, kDecorationFlat});
        }
        if (at == firstFunction) {      // The end of the declarations
            if (makeInt) out.insert(out.end(), {word(4U, kOpTypeInt), intType, 32U, 1U});
            out.insert(out.end(), {word(4U, kOpTypePointer), pointerType, kStorageClassInput, intType});
            out.insert(out.end(), {word(4U, kOpVariable), pointerType, rateVariable, kStorageClassInput});
            out.insert(out.end(), {word(4U, kOpConstant), intType, one, 1U});
            out.insert(out.end(), {word(4U, kOpConstant), intType, two, 2U});
            out.insert(out.end(), {word(4U, kOpConstant), intType, three, 3U});
            out.insert(out.end(), {word(4U, kOpConstant), floatType, floatOne, 0x3F800000U});
        }
        if (at == entryPoint) {         // The built-in joins the entry point's interface
            out.push_back(word(count + 1U, kOpEntryPoint));
            out.insert(out.end(), spirv.begin() + at + 1, spirv.begin() + at + count);
            out.push_back(rateVariable);
            at += count;
            continue;
        }
        if (opcode == kOpFunction) {
            inFunction = true;
            // Does this function take a derivative?
            functionScales = false;
            for (size_t scan = at + count; scan < spirv.size();) {
                const uint32_t scanCount = spirv[scan] >> 16U, scanOpcode = spirv[scan] & 0xFFFFU;
                if (scanOpcode == kOpFunctionEnd) break;
                if (derivativeAxis(scanOpcode) >= 0 && scanCount == 4U) functionScales = true;
                scan += scanCount;
            }
            awaitingFirstBlock = functionScales;
            preambleDue = false;
            invX = invY = 0U;
        } else if (opcode == kOpFunctionEnd) {
            inFunction = false;
        }
        // The rate is read once a function, in its first block after the block's own variables
        if (preambleDue && opcode != kOpVariable && opcode != kOpLine && opcode != kOpNoLine) {
            preambleDue = false;
            const uint32_t rate = fresh(), shifted = fresh(), across = fresh(), down = fresh();
            const uint32_t width = fresh(), height = fresh(), widthFloat = fresh(), heightFloat = fresh();
            invX = fresh(), invY = fresh();
            const uint32_t toFloat = isSigned ? kOpConvertSToF : kOpConvertUToF;
            // ShadingRateKHR: 1 two pixels down, 2 four down, 4 two across, 8 four across
            out.insert(out.end(), {word(4U, kOpLoad), intType, rate, rateVariable});
            out.insert(out.end(), {word(5U, kOpShiftRightLogical), intType, shifted, rate, two});
            out.insert(out.end(), {word(5U, kOpBitwiseAnd), intType, across, shifted, three});
            out.insert(out.end(), {word(5U, kOpBitwiseAnd), intType, down, rate, three});
            out.insert(out.end(), {word(5U, kOpShiftLeftLogical), intType, width, one, across});
            out.insert(out.end(), {word(5U, kOpShiftLeftLogical), intType, height, one, down});
            out.insert(out.end(), {word(4U, toFloat), floatType, widthFloat, width});
            out.insert(out.end(), {word(4U, toFloat), floatType, heightFloat, height});
            out.insert(out.end(), {word(5U, kOpFDiv), floatType, invX, floatOne, widthFloat});
            out.insert(out.end(), {word(5U, kOpFDiv), floatType, invY, floatOne, heightFloat});
        }
        if (const int axis = derivativeAxis(opcode); inFunction && axis >= 0 && count == 4U && invX != 0U && functionScales) {
            const uint32_t type = spirv[at + 1U], result = spirv[at + 2U], operand = spirv[at + 3U];
            bool vector = false;
            for (const uint32_t candidate : floatVectors) vector = vector || candidate == type;
            if (vector || type == floatType) {
                const uint32_t raw = fresh();
                out.insert(out.end(), {spirv[at], type, raw, operand});
                out.insert(out.end(), {word(5U, vector ? kOpVectorTimesScalar : kOpFMul), type, result, raw, axis == 0 ? invX : invY});
                at += count;
                continue;
            }
        }
        out.insert(out.end(), spirv.begin() + at, spirv.begin() + at + count);
        if (awaitingFirstBlock && opcode == kOpLabel) {
            awaitingFirstBlock = false;
            preambleDue = true;
        }
        at += count;
    }
    out[3] = bound;
    return out;
}

} // namespace Fast::Renderer3ds
