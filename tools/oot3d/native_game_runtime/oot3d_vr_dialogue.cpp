#include "oot3d_vr_dialogue.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Oot3dNativeGame {
namespace {

#include "oot3d_vr_dialogue_data.inc"
namespace de {
#include "oot3d_vr_dialogue_de.inc"
}
namespace fr {
#include "oot3d_vr_dialogue_fr.inc"
}
namespace es {
#include "oot3d_vr_dialogue_es.inc"
}
namespace it {
#include "oot3d_vr_dialogue_it.inc"
}


// Pond owner's lesson, follow-up, missed bite and both signs. Keep the native
// choice, record, rules and event controls. Match unmodified EU English only.
constexpr VrDialogueSpan kPond407F[] = {
    {18, 431,
        "You can fish with both hands!\177\034Use your free hand to steady the rod.\177\034Face the water and stand still.\177\001\177\034"
        "Squeeze your free hand's grip on\177\034the butt behind your rod hand, or\177\034just ahead of the reel to steady it.\177\001\177\034"
        "Hold the trigger on your rod hand.\177\034Swing forward a little and let go\177\034of the trigger to cast. B works too!\177\001\177\034"
        "Tap A to brake the line. Once the\177\034lure hits the water, tap B to give\177\034it a twitch. Hold Y to focus.\177\001\177\034"
        "Let go of the rod with your free hand.\177\034Squeeze that grip beside the reel\177\034and turn it. Or just hold A!\177\001\177\034"
        "At the top, turn toward the rod tip,\177\034then down. Reverse reel direction\177\034flips it. Hold A and X for speed.\177\001\177\034"
        "Got a bite\077 Lift the rod quickly\177\034or tap A to set the hook. Reel in\177\034and keep the tip up near shore.", 746},
};
constexpr VrDialogueSpan kPond4080[] = {
    {173, 51,
        "Hold Y to focus on the lure\177\034after you cast.", 44},
};
constexpr VrDialogueSpan kPond4081[] = {
    {0, 59,
        "It got away! Next time, lift the rod\177\034or tap A as soon as you feel a bite.", 74},
};
constexpr VrDialogueSpan kPond4090[] = {
    {24, 359,
        "\177\004\177\036To cast, hold down\177\034\177\036the rod trigger, swing forward\177\034\177\036and let go. Or press B.\177\005\177\001\177\034"
        "\177\004\177\036Brake with A. Twitch with B.\177\034\177\036Grip the butt to steady the rod.\177\034\177\036Grip beside the reel to wind.\177\005\177\001\177\034"
        "\177\004\177\036At a bite, lift the rod or tap A.\177\034\177\036Wind or hold A to reel in.\177\034\177\036Raise the rod near shore.\177\005", 294},
};
constexpr VrDialogueEdit kPondEdits[] = {
    {0x407F, 496, 0x3F491AB4B2BDA8A0ULL, 811, 0x6C73F0766472E58BULL, kPond407F, 1},
    {0x4080, 245, 0x4C9EDD004206E573ULL, 238, 0x1C260757B6AE3EAEULL, kPond4080, 1},
    {0x4081, 61, 0xD558E2BFFECA2E9AULL, 76, 0x5BADF7E31D05DB98ULL, kPond4081, 1},
    {0x4090, 525, 0xD8D9966C26DE231EULL, 460, 0x935D87EC1F20FF5FULL, kPond4090, 1},
    {0x409D, 491, 0x66172B43E4FB8BD7ULL, 426, 0x907AFF9914F158D2ULL, kPond4090, 1},
};

constexpr size_t kQmHeader = 16U;
constexpr size_t kQmRecord = 96U;
constexpr size_t kQmSlots = 9U;              // JP, US-EN, EU-EN, DE, FR, US-FR, ES, US-ES, IT
constexpr size_t kQmEuEnglish = 2U;
constexpr uint32_t kQmMagic = 0x4D51U;       // "QM"
constexpr uint32_t kNone = 0xFFFFFFFFU;

uint32_t Get32(std::span<const uint8_t> bytes, size_t at) {
    uint32_t value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}
uint64_t Get64(std::span<const uint8_t> bytes, size_t at) {
    uint64_t value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}
void Put32(std::vector<uint8_t> &bytes, size_t at, uint32_t value) { std::memcpy(bytes.data() + at, &value, 4U); }

void SetError(std::string *error, const char *message) {
    if (error != nullptr) *error = message;
}

std::span<const VrDialogueEdit> EditsForSlot(size_t slot) {
    switch (slot) {
    case kQmEuEnglish: return VrDialogueEdits();
    case 3: return de::kVrDialogueEdits;
    case 4: return fr::kVrDialogueEdits;
    case 6: return es::kVrDialogueEdits;
    case 8: return it::kVrDialogueEdits;
    default: return {};
    }
}

const VrDialogueEdit *FindEdit(uint32_t id, std::span<const VrDialogueEdit> edits) {
    const auto found = std::lower_bound(edits.begin(), edits.end(), id,
                                        [](const VrDialogueEdit &edit, uint32_t value) { return edit.Id < value; });
    return found != edits.end() && found->Id == id ? &*found : nullptr;
}

} // namespace

std::span<const VrDialogueEdit> VrDialogueEdits() {
    // Sorted by id once (the generated table follows the spreadsheet's order)
    static const std::vector<VrDialogueEdit> sorted = [] {
        std::vector<VrDialogueEdit> edits(std::begin(kVrDialogueEdits), std::end(kVrDialogueEdits));
        edits.insert(edits.end(), std::begin(kPondEdits), std::end(kPondEdits));
        std::sort(edits.begin(), edits.end(), [](const auto &a, const auto &b) { return a.Id < b.Id; });
        return edits;
    }();
    return sorted;
}

uint64_t VrDialogueHash(std::span<const uint8_t> bytes) {
    uint64_t hash = 0xCBF29CE484222325ULL;
    for (const uint8_t byte : bytes) {
        hash ^= byte;
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

VrDialogueOutcome ApplyVrDialogueEdit(const VrDialogueEdit &edit, std::vector<uint8_t> &text) {
    if (text.size() == edit.EditedLength && VrDialogueHash(text) == edit.EditedHash)
        return VrDialogueOutcome::AlreadyApplied;
    if (text.size() != edit.OriginalLength || VrDialogueHash(text) != edit.OriginalHash)
        return VrDialogueOutcome::Different;
    std::vector<uint8_t> out;
    out.reserve(edit.EditedLength);
    size_t cursor = 0;
    for (uint32_t index = 0; index < edit.SpanCount; ++index) {
        const VrDialogueSpan &span = edit.Spans[index];
        if (span.At < cursor || span.At + span.Length > text.size()) return VrDialogueOutcome::Different;
        out.insert(out.end(), text.begin() + static_cast<ptrdiff_t>(cursor), text.begin() + span.At);
        out.insert(out.end(), span.Bytes, span.Bytes + span.BytesLength);
        cursor = span.At + span.Length;
    }
    out.insert(out.end(), text.begin() + static_cast<ptrdiff_t>(cursor), text.end());
    if (out.size() != edit.EditedLength || VrDialogueHash(out) != edit.EditedHash) return VrDialogueOutcome::Different;
    text = std::move(out);
    return VrDialogueOutcome::Applied;
}

std::vector<uint8_t> ApplyVrDialogueToQm(std::span<const uint8_t> qm, VrDialogueStats *stats) {
    VrDialogueStats local;
    VrDialogueStats &count = stats != nullptr ? *stats : local;
    if (qm.size() < kQmHeader || Get32(qm, 0) != kQmMagic) return {};
    const uint64_t entries = Get32(qm, 8);
    if (entries == 0U || kQmHeader + entries * kQmRecord > qm.size()) return {};
    // Each entry's strings, only the five European slots have edits
    std::vector<std::vector<uint8_t>> strings(static_cast<size_t>(entries * kQmSlots));
    std::vector<bool> seen[kQmSlots];
    for (size_t slot = 0; slot < kQmSlots; ++slot) seen[slot].resize(EditsForSlot(slot).size());
    bool changed = false;
    for (size_t entry = 0; entry < entries; ++entry) {
        const size_t record = kQmHeader + entry * kQmRecord;
        for (size_t slot = 0; slot < kQmSlots; ++slot) {
            const uint32_t at = Get32(qm, record + 16U + slot * 8U), length = Get32(qm, record + 20U + slot * 8U);
            if (length == 0U) continue;
            if (uint64_t(at) + length > qm.size()) return {};
            auto &text = strings[entry * kQmSlots + slot];
            text.assign(qm.begin() + at, qm.begin() + at + length);
            const auto edits = EditsForSlot(slot);
            if (edits.empty()) continue;
            const auto *edit = FindEdit(Get32(qm, record), edits);
            if (edit == nullptr) continue;
            seen[slot][static_cast<size_t>(edit - edits.data())] = true;
            switch (ApplyVrDialogueEdit(*edit, text)) {
            case VrDialogueOutcome::Applied: ++count.Applied, changed = true; break;
            case VrDialogueOutcome::AlreadyApplied: ++count.AlreadyApplied; break;
            case VrDialogueOutcome::Different: ++count.Different; break;
            }
        }
    }
    for (const auto &language : seen)
        count.Missing += static_cast<size_t>(std::count(language.begin(), language.end(), false));
    // Tests: TRIAEVUM_VR_TEST_DIALOGUE=<to>:<from>[+][,...] (hex ids) - message <to> reads as <from>'s EU English
    // string (after the rewrite), with its box type and position too when '+' follows; a new game's first boxes
    // (0x109D, 0x109E) then show any message
    std::vector<std::pair<size_t, size_t>> boxCopies;
    if (const char *test = std::getenv("TRIAEVUM_VR_TEST_DIALOGUE"); test != nullptr) {
        const auto entryOf = [&](uint32_t id) {
            for (size_t entry = 0; entry < entries; ++entry)
                if (Get32(qm, kQmHeader + entry * kQmRecord) == id) return entry;
            return size_t(entries);
        };
        for (const char *at = test; at != nullptr && *at != '\0';) {
            unsigned to = 0U, from = 0U;
            char box = 0;
            const int fields = std::sscanf(at, "%x:%x%c", &to, &from, &box);
            if (fields < 2) break;
            const size_t toEntry = entryOf(to), fromEntry = entryOf(from);
            if (toEntry < entries && fromEntry < entries) {
                strings[toEntry * kQmSlots + kQmEuEnglish] = strings[fromEntry * kQmSlots + kQmEuEnglish];
                if (fields == 3 && box == '+') boxCopies.emplace_back(toEntry, fromEntry);
                changed = true;
                std::fprintf(stderr, "TRIAEVUM_VR test dialogue: message 0x%04X reads as 0x%04X%s\n", to, from,
                             fields == 3 && box == '+' ? " (its box too)" : "");
            }
            at = std::strchr(at, ',');
            if (at != nullptr) ++at;
        }
    }
    if (!changed) return {};
    // Rebuilt as the game's own file is laid out
    const size_t tableEnd = kQmHeader + static_cast<size_t>(entries) * kQmRecord;
    size_t size = tableEnd;
    for (const auto &text : strings) size += (text.size() + 3U) & ~size_t{3};
    std::vector<uint8_t> out(size, 0U);
    std::memcpy(out.data(), qm.data(), tableEnd);
    for (const auto &[to, from] : boxCopies)
        std::memcpy(out.data() + kQmHeader + to * kQmRecord + 8U, qm.data() + kQmHeader + from * kQmRecord + 8U, 8U);
    size_t cursor = tableEnd;
    for (size_t entry = 0; entry < entries; ++entry) {
        const size_t record = kQmHeader + entry * kQmRecord;
        for (size_t slot = 0; slot < kQmSlots; ++slot) {
            const auto &text = strings[entry * kQmSlots + slot];
            Put32(out, record + 16U + slot * 8U, text.empty() ? 0U : static_cast<uint32_t>(cursor));
            Put32(out, record + 20U + slot * 8U, static_cast<uint32_t>(text.size()));
            if (text.empty()) continue;
            std::memcpy(out.data() + cursor, text.data(), text.size());
            cursor += (text.size() + 3U) & ~size_t{3};
        }
    }
    return out;
}

void ApplyVrDialogueToMessages(std::map<uint32_t, std::string> &messages) {
    for (auto &[id, text] : messages) {
        // Pause labels can arrive without a language index. Match the
        // original bytes before applying any language's replacement.
        for (size_t slot : {2U, 3U, 4U, 6U, 8U}) {
            const auto *edit = FindEdit(id, EditsForSlot(slot));
            if (!edit || text.size() != edit->OriginalLength) continue;
            std::vector<uint8_t> bytes(text.begin(), text.end());
            if (ApplyVrDialogueEdit(*edit, bytes) == VrDialogueOutcome::Applied) {
                text.assign(bytes.begin(), bytes.end());
                break;
            }
        }
    }
}

bool CollectVrDialoguePatches(const NativeA32RomFsOverlay::BaseReader &read, uint64_t viewSize,
                              std::vector<std::pair<uint64_t, std::vector<uint8_t>>> &patches,
                              std::vector<uint8_t> &tail, VrDialogueStats *stats, std::string *error) {
    const auto readBytes = [&](uint64_t offset, size_t size, std::vector<uint8_t> &bytes) {
        bytes.resize(size);
        return offset <= viewSize && size <= viewSize - offset && read(offset, bytes);
    };
    // Level 3: header, directory and file metadata
    std::vector<uint8_t> header, directories, files;
    if (!readBytes(0U, 0x28U, header) || Get32(header, 0) != 0x28U) {
        SetError(error, "no RomFS level-3 header");
        return false;
    }
    const uint32_t directoryTable = Get32(header, 0x0C), fileTable = Get32(header, 0x1C);
    const uint64_t fileData = Get32(header, 0x24);
    if (!readBytes(directoryTable, Get32(header, 0x10), directories) || !readBytes(fileTable, Get32(header, 0x20), files)) {
        SetError(error, "RomFS metadata unreadable");
        return false;
    }
    const auto nameIs = [](std::span<const uint8_t> table, size_t at, uint32_t length, std::u16string_view name) {
        return length == name.size() * 2U && at + length <= table.size() &&
               std::memcmp(table.data() + at, name.data(), length) == 0;
    };
    const auto childDirectory = [&](uint32_t parent, std::u16string_view name) {
        if (parent + 0x18U > directories.size()) return kNone;
        for (uint32_t child = Get32(directories, parent + 0x08U), guard = 0; child != kNone && guard < 65536U;
             child = Get32(directories, child + 0x04U), ++guard) {
            if (child + 0x18U > directories.size()) return kNone;
            if (nameIs(directories, child + 0x18U, Get32(directories, child + 0x14U), name)) return child;
        }
        return kNone;
    };
    uint32_t directory = childDirectory(0U, u"message");
    if (directory != kNone) directory = childDirectory(directory, u"eu");
    uint32_t file = kNone;
    if (directory != kNone)
        for (uint32_t entry = Get32(directories, directory + 0x0CU), guard = 0; entry != kNone && guard < 65536U;
             entry = Get32(files, entry + 0x04U), ++guard) {
            if (entry + 0x20U > files.size()) break;
            if (nameIs(files, entry + 0x20U, Get32(files, entry + 0x1CU), u"eu.qm")) {
                file = entry;
                break;
            }
        }
    if (file == kNone) {
        SetError(error, "no /message/eu/eu.qm");
        return false;
    }
    const uint64_t dataOffset = Get64(files, file + 0x08U), size = Get64(files, file + 0x10U);
    std::vector<uint8_t> qm;
    if (size > 16U * 1024U * 1024U || !readBytes(fileData + dataOffset, static_cast<size_t>(size), qm)) {
        SetError(error, "eu.qm unreadable");
        return false;
    }
    auto rewritten = ApplyVrDialogueToQm(qm, stats);
    if (rewritten.empty()) {
        SetError(error, "nothing to rewrite in eu.qm");
        return false;
    }
    const uint64_t entryField = fileTable + file + 0x08U;   // u64 data offset, u64 size
    const auto fields = [](uint64_t offset, uint64_t bytes) {
        std::vector<uint8_t> out(16U);
        std::memcpy(out.data(), &offset, 8U);
        std::memcpy(out.data() + 8U, &bytes, 8U);
        return out;
    };
    if (rewritten.size() <= qm.size()) {
        // In its own place: the file entry's size, then the bytes from the first that differs
        if (rewritten.size() != qm.size()) patches.emplace_back(entryField, fields(dataOffset, rewritten.size()));
        size_t first = 0;
        while (first < rewritten.size() && rewritten[first] == qm[first]) ++first;
        if (first < rewritten.size())
            patches.emplace_back(fileData + dataOffset + first,
                                 std::vector<uint8_t>(rewritten.begin() + static_cast<ptrdiff_t>(first), rewritten.end()));
    } else {
        // After the view, 16-byte aligned (as RomFS file data)
        const uint64_t start = (viewSize + 15U) & ~uint64_t{15};
        tail.assign(static_cast<size_t>(start - viewSize), 0U);
        tail.insert(tail.end(), rewritten.begin(), rewritten.end());
        patches.emplace_back(entryField, fields(start - fileData, rewritten.size()));
    }
    return true;
}

std::shared_ptr<const NativeA32RomFsOverlay> BuildVrDialogueOverlay(const NativeA32RomFsOverlay::BaseReader &read,
                                                                     uint64_t viewSize, VrDialogueStats *stats,
                                                                     std::string *error) {
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> patches;
    std::vector<uint8_t> tail;
    if (!CollectVrDialoguePatches(read, viewSize, patches, tail, stats, error)) return nullptr;
    std::sort(patches.begin(), patches.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    auto overlay = NativeA32RomFsOverlay::FromMemory(viewSize, std::move(patches), std::move(tail));
    if (!overlay) SetError(error, "overlay patches out of range");
    return overlay;
}

} // namespace Oot3dNativeGame
