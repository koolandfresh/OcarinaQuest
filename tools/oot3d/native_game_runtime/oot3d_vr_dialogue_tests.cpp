// VR dialogue rewrite: span application and its guards, in-memory RomFS overlays, and (given the player's own
// RomFS) the rewrite of /message/eu/eu.qm through the view the title reads.
//   oot3d_vr_dialogue_tests
//   oot3d_vr_dialogue_tests <romfs.bin> <level-3 offset> <level-3 size> <out eu.qm> [<RomFS mods .o3ro>]
// The second form writes the rewritten file as the title would read it, for
// tools/oot3d/vr_dialogue/build_vr_dialogue.py verify; with an overlay, the rewrite is laid over it.
#include "oot3d_native_a32_romfs_layers.h"
#include "oot3d_native_a32_romfs_overlay.h"
#include "oot3d_vr_dialogue.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace Oot3dNativeGame;

[[noreturn]] void Fail(std::string_view message) {
    std::cerr << "oot3d_vr_dialogue_tests: " << message << '\n';
    std::exit(1);
}

void Require(bool condition, std::string_view message) {
    if (!condition) Fail(message);
}

std::vector<uint8_t> Bytes(std::string_view text) { return {text.begin(), text.end()}; }

void TestSpans() {
    const auto original = Bytes("Press \x7f\x24\x06 to talk.\x7f\x00");
    const auto edited = Bytes("Look at them and press \x7f\x24\x06 to talk.\x7f\x00");
    static constexpr VrDialogueSpan spans[] = {{0, 5, "Look at them and press", 22}};
    const VrDialogueEdit edit{1U, static_cast<uint32_t>(original.size()), VrDialogueHash(original),
                              static_cast<uint32_t>(edited.size()), VrDialogueHash(edited), spans, 1U};
    auto text = original;
    Require(ApplyVrDialogueEdit(edit, text) == VrDialogueOutcome::Applied && text == edited, "spans not applied");
    Require(ApplyVrDialogueEdit(edit, text) == VrDialogueOutcome::AlreadyApplied && text == edited,
            "a rewritten string was rewritten again");
    auto other = Bytes("Press \x7f\x24\x06 to chat.\x7f\x00");
    const auto before = other;
    Require(ApplyVrDialogueEdit(edit, other) == VrDialogueOutcome::Different && other == before,
            "another text was changed");
    // Same length, other bytes: the hash guards it
    auto same = Bytes("Press \x7f\x24\x06 to tall.\x7f\x00");
    Require(ApplyVrDialogueEdit(edit, same) == VrDialogueOutcome::Different, "the hash guard let a different text in");
    // The shipped table: sorted ids, each edit's spans in order and inside its string
    uint32_t last = 0U;
    for (const auto &e : VrDialogueEdits()) {
        Require(e.Id > last, "the table's ids are not unique");
        last = e.Id;
        uint32_t cursor = 0U, length = e.OriginalLength;
        for (uint32_t i = 0; i < e.SpanCount; ++i) {
            Require(e.Spans[i].At >= cursor && e.Spans[i].At + e.Spans[i].Length <= e.OriginalLength,
                    "a span lies outside its string");
            cursor = e.Spans[i].At + e.Spans[i].Length;
            length = length - e.Spans[i].Length + e.Spans[i].BytesLength;
        }
        Require(length == e.EditedLength, "an edit's spans do not give its length");
    }
    Require(!VrDialogueEdits().empty(), "no edits");
}

void TestMemoryOverlay() {
    std::vector<uint8_t> base(32U);
    for (size_t i = 0; i < base.size(); ++i) base[i] = static_cast<uint8_t>(i);
    const NativeA32RomFsOverlay::BaseReader read = [&](uint64_t offset, std::span<uint8_t> bytes) {
        if (offset + bytes.size() > base.size()) return false;
        std::memcpy(bytes.data(), base.data() + offset, bytes.size());
        return true;
    };
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> patches;
    patches.emplace_back(4U, std::vector<uint8_t>{0xAA, 0xBB});
    patches.emplace_back(30U, std::vector<uint8_t>{0xCC, 0xDD});
    auto overlay = NativeA32RomFsOverlay::FromMemory(32U, patches, {0xEE, 0xFF});
    Require(overlay && overlay->ViewSize() == 34U, "in-memory overlay not built");
    std::vector<uint8_t> view(34U);
    Require(overlay->Read(0U, view, read), "in-memory overlay unreadable");
    Require(view[3] == 3U && view[4] == 0xAA && view[5] == 0xBB && view[6] == 6U && view[30] == 0xCC &&
                view[31] == 0xDD && view[32] == 0xEE && view[33] == 0xFF,
            "in-memory overlay reads wrong bytes");
    std::vector<uint8_t> part(3U);
    Require(overlay->Read(31U, part, read) && part[0] == 0xDD && part[1] == 0xEE && part[2] == 0xFF,
            "in-memory overlay's tail read across the base end is wrong");
    Require(!overlay->Read(33U, part, read), "a read past the view succeeded");
    auto overlapping = patches;
    overlapping.emplace_back(5U, std::vector<uint8_t>{1});
    Require(!NativeA32RomFsOverlay::FromMemory(32U, overlapping, {}), "unsorted patches accepted");
    Require(!NativeA32RomFsOverlay::FromMemory(31U, patches, {}), "a patch past the base accepted");
}

// /message/eu/eu.qm of a level-3 view, as the title reads it
std::vector<uint8_t> ReadQm(NativeA32CtrFile &view) {
    const auto read = [&](uint64_t offset, size_t size) {
        std::vector<uint8_t> bytes(size);
        uint32_t got = 0;
        Require(view.Read(offset, bytes, &got) && got == size, "view unreadable");
        return bytes;
    };
    const auto u32 = [](const std::vector<uint8_t> &b, size_t at) {
        uint32_t v;
        std::memcpy(&v, b.data() + at, 4U);
        return v;
    };
    const auto u64 = [](const std::vector<uint8_t> &b, size_t at) {
        uint64_t v;
        std::memcpy(&v, b.data() + at, 8U);
        return v;
    };
    const auto header = read(0U, 0x28U);
    const auto dirs = read(u32(header, 0x0C), u32(header, 0x10));
    const auto files = read(u32(header, 0x1C), u32(header, 0x20));
    const auto named = [&](const std::vector<uint8_t> &t, size_t at, std::u16string_view n) {
        return u32(t, at - 4U) == n.size() * 2U && std::memcmp(t.data() + at, n.data(), n.size() * 2U) == 0;
    };
    auto child = [&](uint32_t parent, std::u16string_view n) {
        for (uint32_t c = u32(dirs, parent + 8U); c != 0xFFFFFFFFU; c = u32(dirs, c + 4U))
            if (named(dirs, c + 0x18U, n)) return c;
        Fail("directory missing");
    };
    const uint32_t eu = child(child(0U, u"message"), u"eu");
    for (uint32_t f = u32(dirs, eu + 0x0CU); f != 0xFFFFFFFFU; f = u32(files, f + 4U))
        if (named(files, f + 0x20U, u"eu.qm")) return read(u32(header, 0x24) + u64(files, f + 8U), u64(files, f + 0x10U));
    Fail("eu.qm missing");
}

int RealImage(int argc, char **argv) {
    const std::string image = argv[1];
    const uint64_t offset = std::strtoull(argv[2], nullptr, 0), size = std::strtoull(argv[3], nullptr, 0);
    std::string error;
    auto view = OpenNativeA32HostFileRange(image, offset, size, &error);
    Require(view != nullptr, error);
    const auto original = ReadQm(*view);
    if (argc > 5) {
        std::ifstream stream(image, std::ios::binary);
        auto mods = NativeA32RomFsOverlay::Load(
            argv[5], size,
            [&](uint64_t at, std::span<uint8_t> bytes) {
                stream.clear();
                stream.seekg(static_cast<std::streamoff>(offset + at));
                stream.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                return static_cast<bool>(stream);
            },
            &error);
        Require(mods != nullptr, error);
        view = ComposeNativeA32RomFsOverlay(view, mods);
        Require(view != nullptr, "RomFS mods do not compose");
        std::cout << "RomFS mods: eu.qm " << original.size() << " -> " << ReadQm(*view).size() << " bytes\n";
    }
    const NativeA32RomFsOverlay::BaseReader reader = [&](uint64_t at, std::span<uint8_t> bytes) {
        uint32_t got = 0;
        return view->Read(at, bytes, &got) && got == bytes.size();
    };
    VrDialogueStats stats;
    auto rewrite = BuildVrDialogueOverlay(reader, view->Size(), &stats, &error);
    std::cout << "rewrite: " << stats.Applied << " applied, " << stats.AlreadyApplied << " already so, "
              << stats.Different << " other text, " << stats.Missing << " absent; view " << view->Size() << " -> "
              << (rewrite ? rewrite->ViewSize() : 0U) << " bytes, " << (rewrite ? rewrite->PatchCount() : 0U)
              << " patches\n";
    Require(rewrite != nullptr, error);
    auto composed = ComposeNativeA32RomFsOverlay(view, rewrite);
    const auto qm = ReadQm(*composed);
    std::cout << "eu.qm as read: " << qm.size() << " bytes (the image's " << original.size() << ")\n";
    std::ofstream(argv[4], std::ios::binary).write(reinterpret_cast<const char *>(qm.data()),
                                                   static_cast<std::streamsize>(qm.size()));
    // Once applied, the view needs nothing more: a second pass finds every message already rewritten
    const NativeA32RomFsOverlay::BaseReader again = [&](uint64_t at, std::span<uint8_t> bytes) {
        uint32_t got = 0;
        return composed->Read(at, bytes, &got) && got == bytes.size();
    };
    VrDialogueStats second;
    Require(!BuildVrDialogueOverlay(again, composed->Size(), &second, &error) && second.Applied == 0U &&
                second.AlreadyApplied == stats.Applied + stats.AlreadyApplied,
            "a second pass rewrote again");
    std::cout << "second pass: " << second.AlreadyApplied << " already so, nothing applied\n";
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    TestSpans();
    TestMemoryOverlay();
    std::cout << "oot3d_vr_dialogue_tests: " << VrDialogueEdits().size() << " edits; unit tests passed\n";
    if (argc >= 5) return RealImage(argc, argv);
    return 0;
}
