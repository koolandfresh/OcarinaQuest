#pragma once

// The files of a RomFS level-3 view: where one is and its bytes, for the code that looks at or changes a file of the
// player's own game at start-up.

#include "oot3d_native_a32_romfs_overlay.h"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Oot3dNativeGame::VrRomFs {

inline uint32_t Get32(std::span<const uint8_t> bytes, size_t at) {
    uint32_t value = 0;
    if (at + 4U <= bytes.size()) std::memcpy(&value, bytes.data() + at, 4U);
    return value;
}
inline uint16_t Get16(std::span<const uint8_t> bytes, size_t at) {
    uint16_t value = 0;
    if (at + 2U <= bytes.size()) std::memcpy(&value, bytes.data() + at, 2U);
    return value;
}
inline uint64_t Get64(std::span<const uint8_t> bytes, size_t at) {
    uint64_t value = 0;
    if (at + 8U <= bytes.size()) std::memcpy(&value, bytes.data() + at, 8U);
    return value;
}

inline constexpr uint32_t kNone = 0xFFFFFFFFU;

struct Files {
    const NativeA32RomFsOverlay::BaseReader &Read;
    uint64_t ViewSize = 0U;
    uint64_t FileData = 0U;
    std::vector<uint8_t> Directories, Entries;

    bool ReadBytes(uint64_t offset, size_t size, std::vector<uint8_t> &bytes) const {
        bytes.resize(size);
        return offset <= ViewSize && size <= ViewSize - offset && Read(offset, bytes);
    }
    bool Open() {
        std::vector<uint8_t> header;
        if (!ReadBytes(0U, 0x28U, header) || Get32(header, 0) != 0x28U) return false;
        FileData = Get32(header, 0x24);
        return ReadBytes(Get32(header, 0x0C), Get32(header, 0x10), Directories) &&
               ReadBytes(Get32(header, 0x1C), Get32(header, 0x20), Entries);
    }
    static bool NameIs(std::span<const uint8_t> table, size_t at, uint32_t length, std::u16string_view name) {
        return length == name.size() * 2U && at + length <= table.size() &&
               std::memcmp(table.data() + at, name.data(), length) == 0;
    }
    // /directories.../file: (its data's view offset, its size)
    std::optional<std::pair<uint64_t, uint64_t>> Find(std::initializer_list<std::u16string_view> path) const {
        uint32_t directory = 0U;
        const auto last = path.end() - 1;
        for (auto part = path.begin(); part != last; ++part) {
            uint32_t found = kNone;
            if (directory + 0x18U > Directories.size()) return std::nullopt;
            for (uint32_t child = Get32(Directories, directory + 0x08U), guard = 0; child != kNone && guard < 65536U;
                 child = Get32(Directories, child + 0x04U), ++guard) {
                if (child + 0x18U > Directories.size()) return std::nullopt;
                if (NameIs(Directories, child + 0x18U, Get32(Directories, child + 0x14U), *part)) {
                    found = child;
                    break;
                }
            }
            if (found == kNone) return std::nullopt;
            directory = found;
        }
        for (uint32_t entry = Get32(Directories, directory + 0x0CU), guard = 0; entry != kNone && guard < 65536U;
             entry = Get32(Entries, entry + 0x04U), ++guard) {
            if (entry + 0x20U > Entries.size()) break;
            if (NameIs(Entries, entry + 0x20U, Get32(Entries, entry + 0x1CU), *last))
                return std::pair{FileData + Get64(Entries, entry + 0x08U), Get64(Entries, entry + 0x10U)};
        }
        return std::nullopt;
    }
};

} // namespace Oot3dNativeGame::VrRomFs
