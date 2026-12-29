#include "oot3d_generated_font.h"

#include "oot3d_game_language.h"
#include "oot3d_native_font_coverage.h"
#include "oot3d_native_font_strokes.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>

namespace Oot3dNativeGame {
namespace {

constexpr std::uint32_t kCell = 64;
// The RomFS directories that can hold the Latin dialogue font, by region.
constexpr const char* kRegions[] = {"eu", "us"};
constexpr const char* kFontName = "ltn16.qbf";

std::uint64_t Fnv1a64(const std::vector<std::uint8_t>& bytes) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const auto byte : bytes) hash = (hash ^ byte) * 0x100000001b3ULL;
    return hash;
}

// A cache file is the drawn font followed by the 64-bit FNV-1a hash of the font, little-endian, so
// that a damaged or truncated file is recognised and drawn again.
constexpr std::size_t kCheckBytes = 8;

std::vector<std::uint8_t> ReadCached(const std::filesystem::path& path, bool* damaged) {
    *damaged = false;
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (bytes.size() <= kCheckBytes) {
        *damaged = true;
        return {};
    }
    std::uint64_t stored = 0;
    for (std::size_t i = 0; i < kCheckBytes; ++i) stored |= static_cast<std::uint64_t>(bytes[bytes.size() - kCheckBytes + i]) << (8U * i);
    bytes.resize(bytes.size() - kCheckBytes);
    if (Fnv1a64(bytes) != stored) {
        *damaged = true;
        return {};
    }
    return bytes;
}

// A drawn font is usable when it carries the source's header, characters and metrics with only
// the cell size changed, and the HD font runtime accepts the pair.
bool Usable(const std::vector<std::uint8_t>& native, const std::vector<std::uint8_t>& drawn) {
    if (native.size() < 16 || drawn.size() < 16) return false;
    const std::size_t directory = 16 + (native[4] | (static_cast<std::size_t>(native[5]) << 8U)) * 8;
    if (native.size() < directory || drawn.size() < directory || drawn[13] != kCell || drawn[14] != kCell) return false;
    for (std::size_t i = 0; i < directory; ++i)
        if (i != 13 && i != 14 && native[i] != drawn[i]) return false;
    NativeFontCoverage coverage;
    return coverage.Load(native, drawn, nullptr);
}

bool WriteFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::error_code ignored;
    std::filesystem::create_directories(path.parent_path(), ignored);
    auto partial = path;
    partial += ".partial";
    {
        std::ofstream file(partial, std::ios::binary | std::ios::trunc);
        std::uint8_t check[kCheckBytes];
        const std::uint64_t hash = Fnv1a64(bytes);
        for (std::size_t i = 0; i < kCheckBytes; ++i) check[i] = static_cast<std::uint8_t>(hash >> (8U * i));
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        file.write(reinterpret_cast<const char*>(check), static_cast<std::streamsize>(kCheckBytes));
        if (!file) {
            std::filesystem::remove(partial, ignored);
            return false;
        }
    }
    std::filesystem::rename(partial, path, ignored);
    if (ignored) std::filesystem::remove(partial, ignored);
    return !ignored;
}

} // namespace

std::vector<std::pair<std::vector<std::uint8_t>, std::vector<std::uint8_t>>>
PrepareGeneratedFonts(const std::filesystem::path& romfs, std::uint64_t offset, std::uint64_t size,
                      const std::filesystem::path& cacheDirectory, std::vector<std::string>* log,
                      const std::filesystem::path& playerFontDirectory) {
    std::vector<std::pair<std::vector<std::uint8_t>, std::vector<std::uint8_t>>> fonts;
    const auto say = [&](const std::string& line) {
        if (log) log->push_back(line);
    };
    for (const char* region : kRegions) {
        auto native = ReadOot3dRomFsFile(romfs, offset, size, region, kFontName);
        if (native.empty()) continue;
        const std::string name = std::string("message/") + region + "/" + kFontName;
        // The player's own font, when one is there and fits this font.
        if (!playerFontDirectory.empty()) {
            const auto own = playerFontDirectory / kFontName;
            std::error_code missing;
            if (std::filesystem::is_regular_file(own, missing)) {
                std::ifstream file(own, std::ios::binary);
                std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
                if (Usable(native, bytes)) {
                    say(name + ": the player's own font is shown (" + own.string() + ")");
                    fonts.emplace_back(std::move(native), std::move(bytes));
                    continue;
                }
                say(name + ": the player's own font " + own.string() +
                    " is not used - it must be this font with 64 x 64 cells and the same characters and metrics");
            }
        }
        char key[64];
        std::snprintf(key, sizeof(key), "ltn16-%016llx-%zu-g%u-%u.qbf", static_cast<unsigned long long>(Fnv1a64(native)),
                      native.size(), kFontDrawnVersion, kCell);
        const auto cached = cacheDirectory.empty() ? std::filesystem::path{} : cacheDirectory / key;
        std::vector<std::uint8_t> drawn;
        if (!cached.empty()) {
            const auto started = std::chrono::steady_clock::now();
            bool damaged = false;
            drawn = ReadCached(cached, &damaged);
            if (damaged || (!drawn.empty() && !Usable(native, drawn))) {
                say(name + ": the cached copy is damaged or not a valid font for it and is drawn again (" + cached.string() + ")");
                drawn.clear();
            } else if (!drawn.empty()) {
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
                char text[64];
                std::snprintf(text, sizeof(text), ": drawn copy taken from the cache in %.0f ms (", ms);
                say(name + text + cached.string() + ")");
            }
        }
        if (drawn.empty()) {
            std::string error;
            std::uint32_t strokes = 0;
            const auto started = std::chrono::steady_clock::now();
            try {
                drawn = DrawQbfFont(native, kCell, &error, &strokes);
            } catch (const std::exception& exception) {
                drawn.clear();
                error = exception.what();
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            if (drawn.empty() || !Usable(native, drawn)) {
                say(name + ": not drawn, the game's own font is shown (" + (error.empty() ? "unusable result" : error) + ")");
                continue;
            }
            char text[128];
            std::snprintf(text, sizeof(text), ": drawn at %u x %u in %.0f ms (%u characters from strokes)", kCell, kCell, ms, strokes);
            std::string line = name + text;
            if (!cached.empty()) line += WriteFile(cached, drawn) ? ", cached as " + cached.string() : ", not cached (" + cached.string() + " cannot be written)";
            say(line);
        }
        fonts.emplace_back(std::move(native), std::move(drawn));
    }
    if (fonts.empty()) say("no Latin dialogue font in the RomFS; the game's own text is shown");
    return fonts;
}

} // namespace Oot3dNativeGame
