#include "oot3d/renderer/azahar_texture_pack.h"
#include "fast/extension/portable_path_setting.h"
#include "fast/renderer/content_hash.h"
#include "azahar_pbr_materials.h"

#include <nlohmann/json.hpp>
#include <stb_image.h>
#include <zlib.h>

#if defined(__ANDROID__)
#include <sys/resource.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace Oot3d::Renderer {
namespace {


bool IsPowerOfTwo(uint32_t value) noexcept {
    return value != 0U && (value & (value - 1U)) == 0U;
}

uint32_t Morton8(uint32_t x, uint32_t y) noexcept {
    return ((x & 0x1U) << 0U) | ((y & 0x1U) << 1U) | ((x & 0x2U) << 1U) | ((y & 0x2U) << 2U) | ((x & 0x4U) << 2U) |
           ((y & 0x4U) << 3U);
}

uint32_t AlignedTextureDimension(uint32_t value) noexcept {
    return std::max<uint32_t>(8U, (value + 7U) & ~7U);
}

void FlipRows(std::span<uint8_t> pixels, uint32_t width, uint32_t height, uint32_t bytesPerPixel) {
    const size_t rowBytes = static_cast<size_t>(width) * bytesPerPixel;
    if (pixels.size() != rowBytes * height) {
        throw std::runtime_error("texture row flip received an invalid byte count");
    }
    for (uint32_t row = 0; row < height / 2U; ++row) {
        auto first = pixels.begin() + static_cast<std::ptrdiff_t>(row * rowBytes);
        auto second = pixels.begin() + static_cast<std::ptrdiff_t>((height - row - 1U) * rowBytes);
        std::swap_ranges(first, first + rowBytes, second);
    }
}

std::vector<uint8_t> MakeLegacyHashBytes(const AzaharTextureRequest& request) {
    if (request.Width == 0U || request.Height == 0U || request.NativeFormat > 13U) {
        throw std::runtime_error("legacy Azahar hash received invalid texture metadata");
    }

    if (request.NativeFormat >= 5U) {
        const size_t expected = static_cast<size_t>(request.Width) * request.Height * 4U;
        if (request.NativeRgba8.size() != expected) {
            throw std::runtime_error("legacy Azahar hash requires decoded RGBA8 bytes");
        }
        std::vector<uint8_t> decoded(request.NativeRgba8.begin(), request.NativeRgba8.end());
        // Azahar's legacy path hashes its OpenGL-oriented detiled buffer.
        FlipRows(decoded, request.Width, request.Height, 4U);
        return decoded;
    }

    constexpr std::array<uint8_t, 5> bytesPerPixel{ 4U, 3U, 2U, 2U, 2U };
    const uint32_t pixelBytes = bytesPerPixel[request.NativeFormat];
    const uint32_t alignedWidth = AlignedTextureDimension(request.Width);
    std::vector<uint8_t> output(static_cast<size_t>(request.Width) * request.Height * pixelBytes);
    for (uint32_t y = 0; y < request.Height; ++y) {
        for (uint32_t x = 0; x < request.Width; ++x) {
            const uint32_t tile = (y / 8U) * (alignedWidth / 8U) + (x / 8U);
            const size_t source = static_cast<size_t>(tile * 64U + Morton8(x % 8U, y % 8U)) * pixelBytes;
            const size_t destination = (static_cast<size_t>(request.Height - y - 1U) * request.Width + x) * pixelBytes;
            if (source + pixelBytes > request.NativeBytes.size()) {
                throw std::runtime_error("legacy Azahar hash source is truncated");
            }
            std::copy_n(request.NativeBytes.begin() + static_cast<std::ptrdiff_t>(source), pixelBytes,
                        output.begin() + static_cast<std::ptrdiff_t>(destination));
        }
    }
    return output;
}

std::string Hex16(uint64_t value) {
    std::ostringstream output;
    output << std::uppercase << std::hex << std::setw(16) << std::setfill('0') << value;
    return output.str();
}

std::string Lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return value;
}

std::filesystem::path ResolveDefaultUserDirectory() {
    if (const char* overridePath = std::getenv("OOT3D_AZAHAR_USER_DIRECTORY");
        overridePath != nullptr && *overridePath != '\0') {
        return std::filesystem::path(overridePath);
    }
#ifdef _WIN32
    if (const char* appData = std::getenv("APPDATA"); appData != nullptr && *appData != '\0') {
        return std::filesystem::path(appData) / "Azahar";
    }
#else
    if (const char* xdgData = std::getenv("XDG_DATA_HOME"); xdgData != nullptr && *xdgData != '\0') {
        return std::filesystem::path(xdgData) / "azahar";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::filesystem::path(home) / ".local/share/azahar";
    }
#endif
    std::error_code error;
    const auto current = std::filesystem::current_path(error);
    return (error ? std::filesystem::path(".") : current) / "Azahar";
}

// The folders and title a configuration uses, per value (UX plan WP-05C):
// OOT3D_AZAHAR_LOAD_DIRECTORY / _DUMP_DIRECTORY, then the F1 folders
// (LoadDirectory / DumpDirectory), then a user folder root (UserDirectory or
// OOT3D_AZAHAR_USER_DIRECTORY, which only supplies <root>/{load,dump}/
// textures/<title>), then the host's managed defaults, then Azahar's own
// user folder. The title: OOT3D_AZAHAR_TITLE_ID, then the installed title the
// host names, then the configuration's. UserDirectory stays empty unless a
// root was named, so ApplyLocked can tell the two fallbacks apart.
AzaharTexturePackConfiguration NormalizeConfiguration(AzaharTexturePackConfiguration configuration) {
    if (configuration.UserDirectory.empty()) {
        if (const char* overridePath = std::getenv("OOT3D_AZAHAR_USER_DIRECTORY");
            overridePath != nullptr && *overridePath != '\0') {
            configuration.UserDirectory = std::filesystem::path(overridePath);
        }
    }
    if (!configuration.UserDirectory.empty()) {
        configuration.UserDirectory = configuration.UserDirectory.lexically_normal();
    }
    if (configuration.HostDefaults.TitleId.has_value()) {
        configuration.TitleId = *configuration.HostDefaults.TitleId;
    }
    // A relative F1 folder names a folder inside the installation, from the
    // settings file's folder, not from the working folder; an absolute one an
    // earlier version stored inside the installation follows it when it moved
    // (issue #124, fast/extension/portable_path_setting.h).
    const auto& settingsDirectory = configuration.HostDefaults.SettingsDirectory;
    for (auto* folder : {&configuration.LoadDirectory, &configuration.DumpDirectory}) {
        if (folder->empty() || settingsDirectory.empty()) continue;
        *folder = folder->has_root_path()
                      ? Fast::Extension::RelocatedPathSetting(
                            *folder, Fast::Extension::PortableInstallationRoot(settingsDirectory))
                      : settingsDirectory / *folder;
    }
    if (const char* loadDirectory = std::getenv("OOT3D_AZAHAR_LOAD_DIRECTORY");
        loadDirectory != nullptr && *loadDirectory != '\0') {
        configuration.LoadDirectory = std::filesystem::path(loadDirectory);
    }
    if (const char* dumpDirectory = std::getenv("OOT3D_AZAHAR_DUMP_DIRECTORY");
        dumpDirectory != nullptr && *dumpDirectory != '\0') {
        configuration.DumpDirectory = std::filesystem::path(dumpDirectory);
    }
    if (!configuration.LoadDirectory.empty()) {
        configuration.LoadDirectory = configuration.LoadDirectory.lexically_normal();
    }
    if (!configuration.DumpDirectory.empty()) {
        configuration.DumpDirectory = configuration.DumpDirectory.lexically_normal();
    }
    if (const char* titleId = std::getenv("OOT3D_AZAHAR_TITLE_ID"); titleId != nullptr && *titleId != '\0') {
        try {
            size_t parsed = 0;
            const uint64_t value = std::stoull(titleId, &parsed, 16);
            if (parsed == std::strlen(titleId)) {
                configuration.TitleId = value;
            }
        } catch (const std::exception&) {}
    }
    return configuration;
}

std::vector<uint8_t> ReadBinaryFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        throw std::runtime_error("unable to open custom texture " + path.string());
    }
    const std::streamsize size = input.tellg();
    if (size <= 0 || static_cast<uint64_t>(size) > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
        throw std::runtime_error("custom texture has an invalid file size");
    }
    input.seekg(0);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!input.read(reinterpret_cast<char*>(bytes.data()), size)) {
        throw std::runtime_error("unable to read custom texture " + path.string());
    }
    return bytes;
}

void AppendBigEndian32(std::vector<uint8_t>& destination, uint32_t value) {
    destination.push_back(static_cast<uint8_t>(value >> 24U));
    destination.push_back(static_cast<uint8_t>(value >> 16U));
    destination.push_back(static_cast<uint8_t>(value >> 8U));
    destination.push_back(static_cast<uint8_t>(value));
}

void AppendPngChunk(std::vector<uint8_t>& png, const std::array<char, 4>& type, std::span<const uint8_t> payload) {
    if (payload.size() > std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("PNG chunk is too large");
    }
    AppendBigEndian32(png, static_cast<uint32_t>(payload.size()));
    const size_t crcOffset = png.size();
    png.insert(png.end(), type.begin(), type.end());
    png.insert(png.end(), payload.begin(), payload.end());
    uLong crc =
        crc32(0L, reinterpret_cast<const Bytef*>(png.data() + crcOffset), static_cast<uInt>(4U + payload.size()));
    AppendBigEndian32(png, static_cast<uint32_t>(crc));
}

void WritePng(const std::filesystem::path& destination, uint32_t width, uint32_t height,
              std::span<const uint8_t> rgba8) {
    const uint64_t rowBytes = static_cast<uint64_t>(width) * 4U;
    const uint64_t filteredSize = (rowBytes + 1U) * height;
    if (width == 0U || height == 0U || rowBytes * height != rgba8.size() ||
        filteredSize > std::numeric_limits<uLong>::max() || filteredSize > std::numeric_limits<size_t>::max()) {
        throw std::runtime_error("PNG encoder received invalid RGBA8 data");
    }

    std::vector<uint8_t> filtered(static_cast<size_t>(filteredSize));
    for (uint32_t row = 0; row < height; ++row) {
        const size_t destinationRow = static_cast<size_t>(row) * (rowBytes + 1U);
        filtered[destinationRow] = 0U;
        std::copy_n(rgba8.begin() + static_cast<std::ptrdiff_t>(row * rowBytes), static_cast<size_t>(rowBytes),
                    filtered.begin() + static_cast<std::ptrdiff_t>(destinationRow + 1U));
    }

    uLongf compressedSize = compressBound(static_cast<uLong>(filtered.size()));
    std::vector<uint8_t> compressed(compressedSize);
    const int result = compress2(compressed.data(), &compressedSize, filtered.data(),
                                 static_cast<uLong>(filtered.size()), Z_BEST_SPEED);
    if (result != Z_OK) {
        throw std::runtime_error("zlib failed while encoding PNG");
    }
    compressed.resize(compressedSize);

    std::vector<uint8_t> png{ 0x89U, 0x50U, 0x4EU, 0x47U, 0x0DU, 0x0AU, 0x1AU, 0x0AU };
    std::vector<uint8_t> header;
    header.reserve(13U);
    AppendBigEndian32(header, width);
    AppendBigEndian32(header, height);
    header.insert(header.end(), { 8U, 6U, 0U, 0U, 0U });
    AppendPngChunk(png, { 'I', 'H', 'D', 'R' }, header);
    AppendPngChunk(png, { 'I', 'D', 'A', 'T' }, compressed);
    AppendPngChunk(png, { 'I', 'E', 'N', 'D' }, std::span<const uint8_t>{});

    std::error_code error;
    std::filesystem::create_directories(destination.parent_path(), error);
    if (error) {
        throw std::runtime_error("unable to create texture dump directory: " + error.message());
    }
    const auto temporary = std::filesystem::path(destination.string() + ".tmp");
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output ||
            !output.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()))) {
            std::filesystem::remove(temporary, error);
            throw std::runtime_error("unable to write texture dump " + destination.string());
        }
    }
    std::filesystem::rename(temporary, destination, error);
    if (error) {
        std::error_code existsError;
        if (std::filesystem::exists(destination, existsError)) {
            std::filesystem::remove(temporary, error);
            return;
        }
        std::filesystem::remove(temporary, error);
        throw std::runtime_error("unable to publish texture dump: " + error.message());
    }
}

struct PackState {
    bool ConfigurationFound = false;
    bool SkipMipmaps = false;
    bool FlipPngFiles = true;
    bool UseNewHash = true;
    std::unordered_map<std::string, std::vector<uint64_t>> MappedHashes;
};

PackState ReadPackState(const std::filesystem::path& packPath, std::string* error) {
    PackState state;
    std::error_code existsError;
    if (!std::filesystem::exists(packPath, existsError) || existsError) {
        // These are Azahar's exact no-pack legacy defaults.
        state.SkipMipmaps = true;
        state.FlipPngFiles = true;
        state.UseNewHash = false;
        return state;
    }
    try {
        std::ifstream input(packPath);
        if (!input) {
            throw std::runtime_error("unable to open pack.json");
        }
        const nlohmann::json document = nlohmann::json::parse(input);
        if (!document.is_object()) {
            throw std::runtime_error("pack.json root is not an object");
        }
        state.ConfigurationFound = true;
        if (const auto options = document.find("options"); options != document.end() && options->is_object()) {
            if (const auto value = options->find("skip_mipmap"); value != options->end() && value->is_boolean()) {
                state.SkipMipmaps = value->get<bool>();
            }
            if (const auto value = options->find("flip_png_files"); value != options->end() && value->is_boolean()) {
                state.FlipPngFiles = value->get<bool>();
            }
            if (const auto value = options->find("use_new_hash"); value != options->end() && value->is_boolean()) {
                state.UseNewHash = value->get<bool>();
            }
        }
        if (const auto textures = document.find("textures"); textures != document.end() && textures->is_object()) {
            for (const auto& item : textures->items()) {
                try {
                    size_t parsed = 0;
                    const uint64_t hash = std::stoull(item.key(), &parsed, 16);
                    if (parsed != item.key().size()) {
                        continue;
                    }
                    const auto addMapping = [&](const std::string& path) {
                        const std::string filename = Lowercase(std::filesystem::path(path).filename().string());
                        if (!filename.empty()) {
                            state.MappedHashes[filename].push_back(hash);
                        }
                    };
                    if (item.value().is_string()) {
                        addMapping(item.value().get<std::string>());
                    } else if (item.value().is_array()) {
                        for (const auto& path : item.value()) {
                            if (path.is_string()) {
                                addMapping(path.get<std::string>());
                            }
                        }
                    }
                } catch (const std::exception&) {}
            }
        }
    } catch (const std::exception& exception) {
        if (error != nullptr) {
            *error = "unable to parse " + packPath.string() + ": " + exception.what();
        }
        state = {};
        state.SkipMipmaps = true;
        state.FlipPngFiles = true;
        state.UseNewHash = false;
    }
    return state;
}

void EnsureDumpPack(const std::filesystem::path& dumpDirectory, bool useNewHash) {
    std::error_code error;
    std::filesystem::create_directories(dumpDirectory, error);
    if (error) {
        throw std::runtime_error("unable to create Azahar dump directory: " + error.message());
    }
    const auto packPath = dumpDirectory / "pack.json";
    if (std::filesystem::exists(packPath, error)) {
        return;
    }
    if (error) {
        throw std::runtime_error("unable to inspect Azahar pack.json: " + error.message());
    }
    const nlohmann::ordered_json document{
        { "author", "citra" },
        { "version", "1.0.0" },
        { "description", "A graphics pack" },
        { "options",
          {
              { "skip_mipmap", false },
              { "flip_png_files", true },
              { "use_new_hash", useNewHash },
          } },
    };
    std::ofstream output(packPath);
    if (!output) {
        throw std::runtime_error("unable to create Azahar pack.json");
    }
    output << document.dump(4);
    if (!output) {
        throw std::runtime_error("unable to write Azahar pack.json");
    }
}

struct IndexedTexture {
    std::filesystem::path Path;
    bool FlipPngFiles = true;
    bool FillClear = false;
    std::shared_ptr<const PicturePainting> Painting;
};

// Texels at least this opaque keep their colour and give it to the clear ones round them
constexpr uint8_t kPaintedAlpha = 192U;

// The clear texels in the colour of the painted ones nearest them: each smaller level holds the mean of the painted
// texels of the one above, and what a level lacks it takes from the next. Alpha is left as it is.
void FillClearTexels(std::vector<uint8_t>& rgba8, uint32_t width, uint32_t height) {
    struct Level {
        uint32_t Width, Height;
        std::vector<uint8_t> Texels;   // colour, and whether there is one
    };
    std::vector<Level> levels;
    const auto smaller = [](const uint8_t* texels, uint32_t w, uint32_t h, uint8_t painted) {
        Level level{(w + 1U) / 2U, (h + 1U) / 2U, {}};
        level.Texels.resize(static_cast<size_t>(level.Width) * level.Height * 4U);
        for (uint32_t y = 0; y < level.Height; ++y)
            for (uint32_t x = 0; x < level.Width; ++x) {
                uint32_t sum[3]{}, count = 0U;
                for (uint32_t sy = y * 2U; sy < std::min(h, y * 2U + 2U); ++sy)
                    for (uint32_t sx = x * 2U; sx < std::min(w, x * 2U + 2U); ++sx) {
                        const uint8_t* texel = texels + (static_cast<size_t>(sy) * w + sx) * 4U;
                        if (texel[3] < painted) continue;
                        for (size_t c = 0; c < 3U; ++c) sum[c] += texel[c];
                        ++count;
                    }
                uint8_t* out = &level.Texels[(static_cast<size_t>(y) * level.Width + x) * 4U];
                for (size_t c = 0; c < 3U && count != 0U; ++c) out[c] = static_cast<uint8_t>((sum[c] + count / 2U) / count);
                out[3] = count != 0U ? 255U : 0U;
            }
        return level;
    };
    levels.push_back(smaller(rgba8.data(), width, height, kPaintedAlpha));
    while (levels.back().Width > 1U || levels.back().Height > 1U)
        levels.push_back(smaller(levels.back().Texels.data(), levels.back().Width, levels.back().Height, 1U));
    if (levels.back().Texels[3] == 0U) return;   // nothing painted
    const auto take = [](uint8_t* texels, uint32_t w, uint32_t h, const Level& from, uint8_t painted) {
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t* texel = texels + (static_cast<size_t>(y) * w + x) * 4U;
                if (texel[3] >= painted) continue;
                std::memcpy(texel, &from.Texels[(static_cast<size_t>(y / 2U) * from.Width + x / 2U) * 4U], 3U);
            }
    };
    for (size_t level = levels.size() - 1U; level > 0U; --level)
        take(levels[level - 1U].Texels.data(), levels[level - 1U].Width, levels[level - 1U].Height, levels[level], 1U);
    take(rgba8.data(), width, height, levels.front(), kPaintedAlpha);
}


std::unordered_map<uint64_t, IndexedTexture> IndexTexturePack(const std::filesystem::path& loadDirectory,
                                                              const PackState& pack, size_t& unsupportedFiles,
                                                              std::unordered_map<uint64_t, IndexedAzaharPbrMaterial>& materials,
                                                              std::string* error) {
    std::unordered_map<uint64_t, IndexedTexture> index;
    unsupportedFiles = 0U;
    std::error_code directoryError;
    if (!std::filesystem::exists(loadDirectory, directoryError) || directoryError) {
        if (directoryError && error != nullptr) {
            *error = "unable to inspect Azahar texture pack: " + directoryError.message();
        }
        return index;
    }
    std::vector<std::filesystem::path> files;
    std::error_code scanError;
    for (std::filesystem::recursive_directory_iterator
             iterator(loadDirectory, std::filesystem::directory_options::skip_permission_denied, scanError),
         end;
         iterator != end && !scanError; iterator.increment(scanError)) {
        if (iterator->is_regular_file()) {
            files.push_back(iterator->path());
        }
    }
    if (scanError && error != nullptr) {
        *error = "unable to scan Azahar texture pack: " + scanError.message();
    }
    std::sort(files.begin(), files.end());
    materials = IndexAzaharPbrMaterials(loadDirectory, files, pack.MappedHashes);
    for (const auto& path : files) {
        const std::string extension = Lowercase(path.extension().string());
        if (extension != ".png" && extension != ".dds" && extension != ".ktx") {
            continue;
        }
        if (IsAzaharPbrSidecar(path)) {
            continue;
        }

        std::vector<uint64_t> hashes;
        const std::string filename = Lowercase(path.filename().string());
        if (const auto mapped = pack.MappedHashes.find(filename); mapped != pack.MappedHashes.end()) {
            hashes = mapped->second;
        }
        if (const auto parsed = ParseAzaharTextureFilenameHash(path);
            parsed.has_value() && std::find(hashes.begin(), hashes.end(), *parsed) == hashes.end()) {
            hashes.push_back(*parsed);
        }
        if (hashes.empty()) {
            continue;
        }
        if (extension != ".png") {
            ++unsupportedFiles;
            continue;
        }
        for (const uint64_t hash : hashes) {
            index.try_emplace(hash, IndexedTexture{ path, pack.FlipPngFiles });
        }
    }
    return index;
}

// A straight-alpha RGBA8 image `scale` times as large, blended between its texels as a linear sampler does.
std::vector<uint8_t> EnlargePicture(std::span<const uint8_t> rgba8, uint32_t width, uint32_t height,
                                    const PicturePainting& painting) {
    const uint32_t scale = std::max(1U, painting.Scale), outWidth = width * scale, outHeight = height * scale;
    std::vector<uint8_t> out(static_cast<size_t>(outWidth) * outHeight * 4U);
    struct Step {
        uint32_t First, Second;
        float Blend;
    };
    // Where a row or column of the enlarged picture lies between the texels from `begin` up to `end`
    const auto step = [scale](uint32_t index, uint32_t begin, uint32_t end) {
        const float at = std::clamp((static_cast<float>(index) + 0.5F) / static_cast<float>(scale) - 0.5F,
                                    static_cast<float>(begin), static_cast<float>(end - 1U));
        const auto first = static_cast<uint32_t>(at);
        return Step{first, std::min(first + 1U, end - 1U), at - static_cast<float>(first)};
    };
    const auto enlarge = [&](uint32_t left, uint32_t top, uint32_t across, uint32_t down) {
        std::vector<Step> columns(static_cast<size_t>(across) * scale);
        for (uint32_t x = 0; x < columns.size(); ++x) columns[x] = step(left * scale + x, left, left + across);
        for (uint32_t y = top * scale; y < (top + down) * scale; ++y) {
            const Step row = step(y, top, top + down);
            const uint8_t* const upper = rgba8.data() + static_cast<size_t>(row.First) * width * 4U;
            const uint8_t* const lower = rgba8.data() + static_cast<size_t>(row.Second) * width * 4U;
            uint8_t* texel = out.data() + (static_cast<size_t>(y) * outWidth + left * scale) * 4U;
            for (const Step& column : columns) {
                for (uint32_t channel = 0; channel < 4U; ++channel) {
                    const auto blended = [&](const uint8_t* texels) {
                        const float first = texels[column.First * 4U + channel], second = texels[column.Second * 4U + channel];
                        return first + (second - first) * column.Blend;
                    };
                    const float above = blended(upper), below = blended(lower);
                    *texel++ = static_cast<uint8_t>(above + (below - above) * row.Blend + 0.5F);
                }
            }
        }
    };
    enlarge(0U, 0U, width, height);
    for (const auto& [left, top, across, down] : painting.Cells)
        if (across > 0U && down > 0U && left < width && across <= width - left && top < height && down <= height - top)
            enlarge(left, top, across, down);
    return out;
}

// The longest side a pack's picture is drawn at (LimitAzaharReplacementSize).
// Packs are made for a PC's memory; a standalone headset has room for an
// area's pictures at this size. 0: no limit.
// Diagnostic: OOT3D_AZAHAR_MAX_SIDE=<n> sets it.
uint32_t LongestPictureSide() {
    static const uint32_t side = [] {
        const char* value = std::getenv("OOT3D_AZAHAR_MAX_SIDE");
        if (value != nullptr && *value != '\0') return static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
#if defined(__ANDROID__)
        return 512U;
#else
        return 0U;
#endif
    }();
    return side;
}

std::shared_ptr<const AzaharTextureReplacement> DecodeReplacement(
    const IndexedTexture& indexed, uint64_t hash, uint64_t generation) {
    const auto input = ReadBinaryFile(indexed.Path);
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* decoded =
        stbi_load_from_memory(input.data(), static_cast<int>(input.size()), &width, &height, &channels, 4);
    if (decoded == nullptr || width <= 0 || height <= 0) {
        const std::string reason =
            stbi_failure_reason() != nullptr ? stbi_failure_reason() : "unknown PNG decode failure";
        if (decoded != nullptr) {
            stbi_image_free(decoded);
        }
        throw std::runtime_error("unable to decode custom texture " + indexed.Path.string() + ": " + reason);
    }
    const uint64_t byteCount = static_cast<uint64_t>(width) * height * 4U;
    if (byteCount > std::numeric_limits<size_t>::max()) {
        stbi_image_free(decoded);
        throw std::runtime_error("custom texture dimensions are too large");
    }
    auto pixels = std::make_shared<std::vector<uint8_t>>(decoded, decoded + static_cast<size_t>(byteCount));
    stbi_image_free(decoded);

    // Azahar flips PNGs into its bottom-left OpenGL staging layout. The
    // native NRI/Vulkan decoder already matches the on-disk dump layout,
    // so only packs that explicitly disable Azahar's flip need conversion.
    if (!indexed.FlipPngFiles) {
        FlipRows(*pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height), 4U);
    }
    if (indexed.FillClear) FillClearTexels(*pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    if (indexed.Painting) indexed.Painting->Paint(*pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height));

    auto replacement = std::make_shared<AzaharTextureReplacement>();
    replacement->Width = static_cast<uint32_t>(width);
    replacement->Height = static_cast<uint32_t>(height);
    replacement->NativeHash = hash;
    replacement->Generation = generation;
    uint32_t levels = 1U;
    auto mips = BuildAzaharReplacementMipChain(*pixels, replacement->Width, replacement->Height, levels);
    if (levels > 1U) {
        replacement->MipsRgba8 = std::make_shared<const std::vector<uint8_t>>(std::move(mips));
        replacement->MipLevels = levels;
    }
    replacement->Rgba8 = std::move(pixels);
    replacement->SourcePath = indexed.Path;
    // The size of the texture it replaces, as the format names its files: tex1_<width>x<height>_<hash>...
    unsigned nativeWidth = 0U, nativeHeight = 0U;
    if (std::sscanf(indexed.Path.filename().string().c_str(), "tex1_%ux%u_", &nativeWidth, &nativeHeight) != 2)
        nativeWidth = nativeHeight = 0U;
    uint32_t longestSide = LongestPictureSide();
    if (longestSide != 0U && indexed.Painting)
        longestSide = std::max(longestSide, std::max(nativeWidth, nativeHeight) * indexed.Painting->Scale);
    LimitAzaharReplacementSize(*replacement, longestSide, nativeWidth, nativeHeight);
    replacement->PixelContentHash = AzaharCityHash64(*replacement->Rgba8);
    return replacement;
}

// What a decoded picture holds in memory: its base level and its mip chain.
uint64_t DecodedPictureBytes(const AzaharTextureReplacement& picture) noexcept {
    return (picture.Rgba8 != nullptr ? picture.Rgba8->size() : 0U) +
           (picture.MipsRgba8 != nullptr ? picture.MipsRgba8->size() : 0U);
}

// The decoded pictures kept ready by default. A whole pack decodes to many
// times this (a 4K pack to over 20 GiB with its mip chains); the renderer
// holds its own copies on the GPU, so only the pictures of the last scenes
// need to stay for a quick upload.
// A standalone headset shares a few gigabytes between the game, the graphics
// driver and the system: only what waits for its upload stays there.
#if defined(__ANDROID__)
constexpr uint64_t kDefaultDecodedPictureBudgetBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::chrono::milliseconds kDefaultDecodedPictureGrace{500};
#else
constexpr uint64_t kDefaultDecodedPictureBudgetBytes = 1024ULL * 1024ULL * 1024ULL;
constexpr std::chrono::milliseconds kDefaultDecodedPictureGrace{2000};
#endif
// How deep beneath the player's folder a pack's own folder is looked for.
constexpr int kPackRootSearchDepth = 8;

// The pack's threads run below the game's, the renderer's and the headset's
// on a standalone headset, which has no core to spare for them.
void LowerPackThreadPriority() noexcept {
#if defined(__ANDROID__)
    setpriority(PRIO_PROCESS, 0, 10);   // the calling thread
#endif
}

struct DumpJob {
    uint64_t Hash = 0;
    uint32_t Width = 0;
    uint32_t Height = 0;
    std::filesystem::path Destination;
    std::vector<uint8_t> Rgba8;
};

struct LoadJob {
    uint64_t Hash = 0;
    uint64_t Generation = 0;
    IndexedTexture Texture;
    std::optional<IndexedAzaharPbrMaterial> Material;
    AzaharMaterialIdentity Identity;
    std::shared_ptr<std::promise<AzaharImageLoadResult>> EditorImage;
};

} // namespace

void LimitAzaharReplacementSize(AzaharTextureReplacement& picture, uint32_t longestSide,
                                uint32_t nativeWidth, uint32_t nativeHeight) {
    if (longestSide == 0U || picture.MipsRgba8 == nullptr) return;
    size_t offset = 0U, size = 0U;   // the level it starts at, in the chain
    uint32_t levels = picture.MipLevels;
    while (levels > 1U && std::max(picture.Width, picture.Height) > longestSide) {
        const uint32_t width = std::max(1U, picture.Width / 2U), height = std::max(1U, picture.Height / 2U);
        if (width < nativeWidth || height < nativeHeight) break;
        offset += size;
        size = static_cast<size_t>(width) * height * 4U;
        picture.Width = width, picture.Height = height;
        --levels;
    }
    if (levels == picture.MipLevels) return;
    const auto chain = std::move(picture.MipsRgba8);
    const auto base = chain->begin() + static_cast<std::ptrdiff_t>(offset);
    const auto rest = base + static_cast<std::ptrdiff_t>(size);
    picture.Rgba8 = std::make_shared<const std::vector<uint8_t>>(base, rest);
    picture.MipsRgba8 = levels > 1U ? std::make_shared<const std::vector<uint8_t>>(rest, chain->end()) : nullptr;
    picture.MipLevels = levels;
}

std::vector<uint8_t> BuildAzaharReplacementMipChain(
    std::span<const uint8_t> rgba8, uint32_t width, uint32_t height, uint32_t& levels) {
    levels = 1U;
    if (width == 0U || height == 0U || rgba8.size() != static_cast<size_t>(width) * height * 4U) return {};
    // sRGB-encoded texels average in linear light; alpha weights the colour
    // so transparent texels add no fringe.
    static const auto toLinear = [] {
        std::array<float, 256> table{};
        for (size_t value = 0; value < table.size(); ++value) {
            const float encoded = static_cast<float>(value) / 255.0F;
            table[value] = encoded <= 0.04045F ? encoded / 12.92F
                                               : std::pow((encoded + 0.055F) / 1.055F, 2.4F);
        }
        return table;
    }();
    static const auto toEncoded = [] {
        std::array<uint8_t, 4096> table{};
        for (size_t index = 0; index < table.size(); ++index) {
            const float linear = static_cast<float>(index) / static_cast<float>(table.size() - 1U);
            const float encoded = linear <= 0.0031308F ? linear * 12.92F
                                                       : 1.055F * std::pow(linear, 1.0F / 2.4F) - 0.055F;
            table[index] = static_cast<uint8_t>(std::clamp(encoded * 255.0F + 0.5F, 0.0F, 255.0F));
        }
        return table;
    }();
    const auto encode = [&](float linear) {
        return toEncoded[static_cast<size_t>(std::clamp(linear, 0.0F, 1.0F) * 4095.0F + 0.5F)];
    };
    // A cut-out (alpha-tested) image: nearly every texel fully transparent or
    // opaque, with some of each. Averaging thins its coverage level by level
    // (distant grass vanishes), so each level's alpha is scaled to keep the
    // base's share of texels at or above one half.
    const size_t texels = static_cast<size_t>(width) * height;
    size_t clear = 0U, solid = 0U;
    for (size_t index = 0; index < texels; ++index) {
        const uint8_t alpha = rgba8[index * 4U + 3U];
        clear += alpha < 16U ? 1U : 0U;
        solid += alpha > 239U ? 1U : 0U;
    }
    const bool cutout = clear * 100U >= texels && solid * 100U >= texels && (clear + solid) * 10U >= texels * 9U;
    size_t covered = 0U;
    for (size_t index = 0; cutout && index < texels; ++index) covered += rgba8[index * 4U + 3U] >= 128U ? 1U : 0U;
    const double coverage = static_cast<double>(covered) / static_cast<double>(texels);

    std::vector<uint8_t> chain;
    // Read the original level directly. After each append, reacquire the view
    // from the possibly reallocated chain before any further reads.
    std::span<const uint8_t> previous = rgba8;
    uint32_t previousWidth = width, previousHeight = height;
    std::vector<float> alphas;
    while (previousWidth > 1U || previousHeight > 1U) {
        const uint32_t levelWidth = std::max(1U, previousWidth / 2U);
        const uint32_t levelHeight = std::max(1U, previousHeight / 2U);
        std::vector<uint8_t> level(static_cast<size_t>(levelWidth) * levelHeight * 4U);
        alphas.assign(static_cast<size_t>(levelWidth) * levelHeight, 0.0F);
        for (uint32_t y = 0; y < levelHeight; ++y) {
            for (uint32_t x = 0; x < levelWidth; ++x) {
                float colour[3]{}, plain[3]{}, alpha = 0.0F;
                for (uint32_t dy = 0; dy < 2U; ++dy) {
                    for (uint32_t dx = 0; dx < 2U; ++dx) {
                        const uint32_t sx = std::min(previousWidth - 1U, x * 2U + dx);
                        const uint32_t sy = std::min(previousHeight - 1U, y * 2U + dy);
                        const uint8_t* texel = &previous[(static_cast<size_t>(sy) * previousWidth + sx) * 4U];
                        const float weight = static_cast<float>(texel[3]) / 255.0F;
                        for (int channel = 0; channel < 3; ++channel) {
                            const float linear = toLinear[texel[channel]];
                            colour[channel] += linear * weight;
                            plain[channel] += linear;
                        }
                        alpha += weight;
                    }
                }
                uint8_t* out = &level[(static_cast<size_t>(y) * levelWidth + x) * 4U];
                for (int channel = 0; channel < 3; ++channel)
                    out[channel] = encode(alpha > 0.0F ? colour[channel] / alpha : plain[channel] * 0.25F);
                alphas[static_cast<size_t>(y) * levelWidth + x] = alpha * 0.25F;
            }
        }
        float scale = 1.0F;
        if (cutout) {
            // The smallest scale whose share of texels at or above one half
            // reaches the base's coverage (the share grows with the scale).
            const auto share = [&](float candidate) {
                size_t count = 0U;
                for (const float value : alphas) count += value * candidate >= 0.5F ? 1U : 0U;
                return static_cast<double>(count) / static_cast<double>(alphas.size());
            };
            float low = 0.0F, high = 4.0F;
            for (int step = 0; step < 16; ++step) {
                const float middle = (low + high) * 0.5F;
                (share(middle) >= coverage ? high : low) = middle;
            }
            scale = high;
        }
        for (size_t index = 0; index < alphas.size(); ++index)
            level[index * 4U + 3U] =
                static_cast<uint8_t>(std::clamp(alphas[index] * scale * 255.0F + 0.5F, 0.0F, 255.0F));
        chain.insert(chain.end(), level.begin(), level.end());
        previous = std::span<const uint8_t>(chain).last(level.size());
        previousWidth = levelWidth;
        previousHeight = levelHeight;
        ++levels;
    }
    return chain;
}

uint64_t AzaharCityHash64(std::span<const uint8_t> bytes) noexcept {
    return ::Fast::Renderer::ContentHash64(bytes);
}

uint64_t ComputeAzaharTextureHash(const AzaharTextureRequest& request, bool useNewHash, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    try {
        if (request.NativeBytes.empty()) {
            throw std::runtime_error("Azahar texture hash requires native PICA bytes");
        }
        if (useNewHash) {
            return AzaharCityHash64(request.NativeBytes);
        }
        const auto legacy = MakeLegacyHashBytes(request);
        return AzaharCityHash64(legacy);
    } catch (const std::exception& exception) {
        if (error != nullptr) {
            *error = exception.what();
        }
        return 0U;
    }
}

std::string MakeAzaharTextureFilename(uint16_t width, uint16_t height, uint64_t hash, uint8_t nativeFormat,
                                      uint32_t mipLevel) {
    return "tex1_" + std::to_string(width) + "x" + std::to_string(height) + "_" + Hex16(hash) + "_" +
           std::to_string(nativeFormat) + "_mip" + std::to_string(mipLevel) + ".png";
}

std::filesystem::path FindAzaharTexturePackRoot(const std::filesystem::path& folder) {
    std::error_code error;
    if (folder.empty() || !std::filesystem::is_directory(folder, error) || error) return {};
    // A texture file beneath `directory`: any image a pack.json may name, or
    // (`namedByHash`) only one whose own name carries its texture's hash.
    const auto holdsTexture = [](const std::filesystem::path& directory, bool namedByHash) {
        std::error_code scanError;
        for (std::filesystem::recursive_directory_iterator
                 iterator(directory, std::filesystem::directory_options::skip_permission_denied, scanError),
             end;
             !scanError && iterator != end; iterator.increment(scanError)) {
            std::error_code typeError;
            if (!iterator->is_regular_file(typeError) || typeError) continue;
            const std::string extension = Lowercase(iterator->path().extension().string());
            if (extension != ".png" && extension != ".dds" && extension != ".ktx") continue;
            if (!namedByHash || ParseAzaharTextureFilenameHash(iterator->path()).has_value()) return true;
        }
        return false;
    };
    // Level by level, each level's folders in name order: the shallowest
    // pack.json, and of two packs side by side the first by name.
    std::vector<std::filesystem::path> level{folder};
    for (int depth = 0; depth <= kPackRootSearchDepth && !level.empty(); ++depth) {
        std::sort(level.begin(), level.end());
        std::vector<std::filesystem::path> next;
        for (const auto& directory : level) {
            std::error_code fileError;
            if (std::filesystem::is_regular_file(directory / "pack.json", fileError) && !fileError &&
                holdsTexture(directory, false))
                return directory;
            std::error_code listError;
            for (std::filesystem::directory_iterator
                     iterator(directory, std::filesystem::directory_options::skip_permission_denied, listError),
                 end;
                 !listError && iterator != end; iterator.increment(listError)) {
                std::error_code typeError;
                if (iterator->is_directory(typeError) && !typeError) next.push_back(iterator->path());
            }
        }
        level = std::move(next);
    }
    return holdsTexture(folder, true) ? folder : std::filesystem::path{};
}

class AzaharTexturePackRuntime::Impl {
  public:
    Impl() {
        // Diagnostic: OOT3D_AZAHAR_DECODED_BUDGET_MIB=<n> keeps at most n MiB
        // of decoded pictures ready, to exercise their release and reload.
        if (const char* budget = std::getenv("OOT3D_AZAHAR_DECODED_BUDGET_MIB"); budget != nullptr && *budget != '\0')
            mDecodedBudget = std::strtoull(budget, nullptr, 10) << 20U;
        mWorker = std::thread([this] {
            LowerPackThreadPriority();
            WorkerMain();
        });
    }
    ~Impl() {
        {
            std::scoped_lock lock(mMutex);
            mStopping = true;
        }
        mWorkAvailable.notify_all();
        mWorker.join();
        for (auto& decoder : mDecoders) decoder.join();
    }

    void Configure(AzaharTexturePackConfiguration configuration) {
        std::scoped_lock lock(mMutex);
        mRequested = std::move(configuration);
        ApplyRequestedLocked();
    }

    void SetBaseDirectories(std::vector<std::filesystem::path> directories) {
        for (auto& directory : directories) directory = directory.lexically_normal();
        std::scoped_lock lock(mMutex);
        mBaseDirectories = std::move(directories);
        if (mConfigured) ApplyRequestedLocked();
    }

    void FillClearTexelsOf(std::unordered_set<uint64_t> contentHashes) {
        std::scoped_lock lock(mMutex);
        mClearFilled = std::move(contentHashes);
    }

    void PaintPictures(std::unordered_map<uint64_t, PicturePainting> paintings) {
        std::scoped_lock lock(mMutex);
        mPaintings.clear();
        for (auto& [hash, painting] : paintings)
            if (painting.Paint) mPaintings.emplace(hash, std::make_shared<const PicturePainting>(std::move(painting)));
    }

    std::optional<std::vector<uint8_t>> PaintNative(uint64_t contentHash, std::span<const uint8_t> rgba8, uint32_t& width,
                                                    uint32_t& height) const {
        std::shared_ptr<const PicturePainting> painting;
        {
            std::scoped_lock lock(mMutex);
            const auto found = mPaintings.find(contentHash);
            if (found == mPaintings.end()) return std::nullopt;
            painting = found->second;
        }
        if (width == 0U || height == 0U || rgba8.size() != static_cast<size_t>(width) * height * 4U) return std::nullopt;
        const uint32_t scale = std::max(1U, painting->Scale);
        auto picture = EnlargePicture(rgba8, width, height, *painting);
        width *= scale, height *= scale;
        painting->Paint(picture, width, height);
        return picture;
    }

    void SetHostDefaults(AzaharTextureHostDefaults defaults) {
        if (!defaults.LoadDirectory.empty()) defaults.LoadDirectory = defaults.LoadDirectory.lexically_normal();
        if (!defaults.DumpDirectory.empty()) defaults.DumpDirectory = defaults.DumpDirectory.lexically_normal();
        std::scoped_lock lock(mMutex);
        mHostDefaults = std::move(defaults);
        if (mConfigured) ApplyRequestedLocked();
    }

    // The last settings with the host-owned parts (base packs, managed
    // defaults), which every settings Configure keeps.
    void ApplyRequestedLocked() {
        auto configuration = mRequested;
        configuration.BaseDirectories = mBaseDirectories;
        configuration.HostDefaults = mHostDefaults;
        ApplyLocked(NormalizeConfiguration(std::move(configuration)));
    }

    // True once the folder holds a regular file anywhere beneath it; a folder
    // with only empty subfolders (or none at all) holds no pack.
    static bool HoldsRegularFile(const std::filesystem::path& directory) {
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator
                 iterator(directory, std::filesystem::directory_options::skip_permission_denied, error),
             end;
             !error && iterator != end; iterator.increment(error)) {
            std::error_code typeError;
            if (iterator->is_regular_file(typeError)) return true;
        }
        return false;
    }

    // One folder per NormalizeConfiguration's order. An existing pack in
    // Azahar's own folder keeps loading while the host's managed load folder
    // holds no file (an installed pack never disappears before the user
    // imports one); once the managed folder holds a pack it wins (UX plan
    // WP-07, shared with Forge's inventory). Dumps go to the managed default.
    static std::filesystem::path ResolveFolder(const AzaharTexturePackConfiguration& configuration,
                                               const std::filesystem::path& chosen,
                                               const std::filesystem::path& managed, const char* kind,
                                               bool keepExistingAzaharFolder) {
        if (!chosen.empty()) return chosen;
        const auto title = Hex16(configuration.TitleId);
        if (!configuration.UserDirectory.empty()) return configuration.UserDirectory / kind / "textures" / title;
        const auto azahar = (ResolveDefaultUserDirectory() / kind / "textures" / title).lexically_normal();
        if (managed.empty()) return azahar;
        std::error_code error;
        if (keepExistingAzaharFolder && std::filesystem::is_directory(azahar, error) && !HoldsRegularFile(managed))
            return azahar;
        return managed;
    }

    std::filesystem::path ResolveLoadFolderLocked() const {
        return ResolveFolder(mConfiguration, mConfiguration.LoadDirectory, mConfiguration.HostDefaults.LoadDirectory,
                             "load", true);
    }

    void ApplyLocked(AzaharTexturePackConfiguration configuration, bool force = false) {
        if (!force && mConfigured && configuration == mConfiguration) return;
        mConfiguration = std::move(configuration);
        mConfigured = true;
        ++mGeneration;
        ++mMaterialRevision;
        mPreview.reset();
        mPreviewSeamStatus.clear();
        mIndexReady = false;
        mIndex.clear();
        mMaterialIndex.clear();
        mReplacementCache.clear();
        RecountDecodedLocked();
        mMaterialCache.clear();
        mFailedLoadHashes.clear();
        mFailedMaterialHashes.clear();
        mDumpedHashes.clear();
        mLoadDirectory = ResolveLoadFolderLocked();
        mDumpDirectory = ResolveFolder(mConfiguration, mConfiguration.DumpDirectory,
                                       mConfiguration.HostDefaults.DumpDirectory, "dump", false);
        RequestRebuildLocked();
    }

    // A pack imported into the managed folder can move the load folder
    // without a settings change: then the pack is reset as for a new
    // configuration; otherwise the same folder is re-indexed.
    void Reload() {
        std::scoped_lock lock(mMutex);
        if (!mConfigured) return;
        if (ResolveLoadFolderLocked() != mLoadDirectory) {
            auto configuration = mConfiguration;
            ApplyLocked(std::move(configuration), true);
            return;
        }
        RequestRebuildLocked();
    }

    AzaharTextureHostDefaults HostDefaults() const {
        std::scoped_lock lock(mMutex);
        return mHostDefaults;
    }

    std::shared_ptr<const AzaharTextureReplacement> ResolveAndMaybeDump(const AzaharTextureRequest& request) {
        WaitForPendingLoads();
        const auto result = ResolveOrQueue(request);
        WaitForPendingLoads();
        return PollQueued(result.NativeHash).Replacement;
    }

    AzaharTextureResolveResult ResolveOrQueue(const AzaharTextureRequest& request) {
        bool dumpEnabled, loadEnabled, dumpUsesNewHash, loadUsesNewHash;
        uint64_t generation;
        std::filesystem::path dumpDirectory;
        {
            std::scoped_lock lock(mMutex);
            if (!mConfigured) return {};
            if (!mIndexReady) return {AzaharTextureResolveState::Pending, 0U, nullptr};
            dumpEnabled = mConfiguration.DumpTextures;
            loadEnabled = LoadsTexturesLocked();
            dumpUsesNewHash = mDumpUsesNewHash;
            loadUsesNewHash = mPack.UseNewHash;
            generation = mGeneration;
            if (dumpEnabled) dumpDirectory = mDumpDirectory;
        }
        std::string error;
        std::optional<uint64_t> modern, legacy;
        const auto hashFor = [&](bool modernMode) {
            auto& value = modernMode ? modern : legacy;
            if (!value) value = ComputeAzaharTextureHash(request, modernMode, &error);
            return *value;
        };
        if (dumpEnabled) {
            const auto hash = hashFor(dumpUsesNewHash);
            if (error.empty()) QueueDump(request, hash, generation, dumpDirectory);
        }
        if (!error.empty()) {
            SetError(std::move(error));
            return {AzaharTextureResolveState::Failed, 0U, nullptr};
        }
        const auto hash = hashFor(loadUsesNewHash);
        if (!error.empty()) {
            SetError(std::move(error));
            return {AzaharTextureResolveState::Failed, 0U, nullptr};
        }
        if (!loadEnabled) return {AzaharTextureResolveState::Disabled, hash, nullptr, true, loadUsesNewHash};
        std::scoped_lock lock(mMutex);
        if (generation != mGeneration || !LoadsTexturesLocked()) return {};
        const auto indexed = mIndex.find(hash);
        if (indexed == mIndex.end()) return {AzaharTextureResolveState::Missing, hash, nullptr, true, mPack.UseNewHash};
        if (request.ContentHash != 0U && mClearFilled.contains(request.ContentHash)) indexed->second.FillClear = true;
        if (const auto painting = mPaintings.find(request.ContentHash); painting != mPaintings.end())
            indexed->second.Painting = painting->second;
        const auto cached = mReplacementCache.find(hash);
        if (cached == mReplacementCache.end() || cached->second->Generation != mGeneration)
            QueueLoadLocked(hash, indexed->second);
        return PollLocked(hash);
    }

    AzaharTextureResolveResult PollQueued(uint64_t hash) const {
        std::scoped_lock lock(mMutex);
        return PollLocked(hash);
    }

    AzaharTextureResolveResult PollOrQueue(uint64_t hash) {
        std::scoped_lock lock(mMutex);
        const auto result = PollLocked(hash);
        if (result.State != AzaharTextureResolveState::Missing) return result;
        // Indexed, and neither ready, failed nor on its way: its decoded
        // picture was let go after it was resolved.
        const auto indexed = mIndex.find(hash);
        if (indexed == mIndex.end()) return result;
        QueueLoadLocked(hash, indexed->second);
        return PollLocked(hash);
    }

    void SetDecodedPictureBudget(uint64_t bytes, double graceSeconds) {
        std::scoped_lock lock(mMutex);
        mDecodedBudget = bytes;
        mDecodedGrace = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(std::max(0.0, graceSeconds)));
        TrimDecodedLocked(std::chrono::steady_clock::now());
    }

    void TrimDecodedPictures() {
        std::scoped_lock lock(mMutex);
        if (mDecodedBytes <= mDecodedBudget) return;
        TrimDecodedLocked(std::chrono::steady_clock::now());
    }

    AzaharMaterialResolveResult ResolveMaterialOrQueue(uint64_t hash, uint64_t expectedGeneration) {
        std::scoped_lock lock(mMutex);
        if (!mConfiguration.LoadCustomTextures || expectedGeneration != mGeneration) return {};
        if (!mIndexReady) return {AzaharTextureResolveState::Pending, nullptr};
        const auto indexed = mMaterialIndex.find(hash);
        if (indexed == mMaterialIndex.end()) return {AzaharTextureResolveState::Missing, nullptr};
        const auto cached = mMaterialCache.find(hash);
        if (!indexed->second.Error.empty()) {
            mFailedMaterialHashes.insert(hash);
        } else if ((cached == mMaterialCache.end() || cached->second->Generation != mGeneration) &&
                   !mFailedMaterialHashes.contains(hash) && !mPendingMaterialGenerations.contains(hash)) {
            LoadJob job;
            job.Hash = hash;
            job.Generation = mGeneration;
            job.Texture.FlipPngFiles = mPack.FlipPngFiles;
            job.Material = indexed->second;
            job.Identity = {mConfiguration.TitleId, hash, mPack.UseNewHash};
            if (const auto color = mIndex.find(hash); color != mIndex.end())
                job.Texture = color->second;
            if (!indexed->second.BaseColorTexture.empty())
                job.Texture.Path = indexed->second.BaseColorTexture;
            mPendingMaterialGenerations.emplace(hash, mGeneration);
            mLoadJobs.push_back(std::move(job));
            ++mPendingLoads;
            mWorkAvailable.notify_all();
        }
        if (cached != mMaterialCache.end())
            return {AzaharTextureResolveState::Ready, cached->second,
                    mPreview && mPreview->NativeHash == hash
                        ? std::optional(mPreview->Parameters) : std::nullopt};
        return {mFailedMaterialHashes.contains(hash) ? AzaharTextureResolveState::Failed : AzaharTextureResolveState::Pending, nullptr};
    }

    void ReportMaterialUploadFailure(uint64_t hash, uint64_t generation, std::string error) {
        std::scoped_lock lock(mMutex);
        if (generation != mGeneration) return;
        mFailedMaterialHashes.insert(hash);
        mLastError = std::move(error);
    }

    AzaharTexturePackStatus Snapshot() const {
        std::scoped_lock lock(mMutex);
        AzaharTexturePackStatus status;
        status.DumpTextures = mConfiguration.DumpTextures;
        status.LoadCustomTextures = mConfiguration.LoadCustomTextures;
        status.PackConfigurationFound = mPack.ConfigurationFound;
        status.PackUsesNewHash = mPack.UseNewHash;
        status.Generation = mGeneration;
        status.IndexedTextures = mIndex.size();
        status.LoadedTextures = mReplacementCache.size();
        status.DumpedTextures = mDumpedCount;
        status.PendingDumps = mPendingDumps;
        status.PendingLoads = mPendingLoads;
        status.FailedLoads = mFailedLoadHashes.size();
        status.UnsupportedTextureFiles = mUnsupportedFiles;
        status.IndexPending = mRebuildRequested || mBuilding;
        status.TitleId = mConfiguration.TitleId;
        status.IndexedMaterials = mMaterialIndex.size();
        status.LoadedMaterials = mMaterialCache.size();
        status.FailedMaterials = mFailedMaterialHashes.size();
        status.DecodedBytes = mDecodedBytes;
        status.ReleasedTextures = mReleasedTextures;
        status.LoadDirectory = mLoadDirectory;
        status.DumpDirectory = mDumpDirectory;
        status.LastError = mLastError;
        return status;
    }
    uint64_t Generation() const {
        std::scoped_lock lock(mMutex);
        return mGeneration;
    }
    std::vector<AzaharMaterialCatalogEntry> MaterialCatalog() const {
        std::scoped_lock lock(mMutex);
        std::vector<AzaharMaterialCatalogEntry> result;
        result.reserve(mMaterialIndex.size());
        for (const auto& [hash, definition] : mMaterialIndex)
            result.push_back({hash, definition});
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.NativeHash < b.NativeHash; });
        return result;
    }
    std::future<AzaharImageLoadResult> LoadEditorImage(std::filesystem::path path) {
        LoadJob job;
        job.Texture.Path = std::move(path);
        job.EditorImage = std::make_shared<std::promise<AzaharImageLoadResult>>();
        auto result = job.EditorImage->get_future();
        std::scoped_lock lock(mMutex);
        mLoadJobs.push_back(std::move(job));
        ++mPendingLoads;
        mWorkAvailable.notify_all();
        return result;
    }
    void SetMaterialPreview(std::optional<AzaharMaterialParameterPreview> preview) {
        std::scoped_lock lock(mMutex);
        if (mPreview == preview) return;
        mPreview = std::move(preview);
        mPreviewSeamStatus.clear();
        ++mMaterialRevision;
    }
    uint64_t MaterialRevision() const {
        std::scoped_lock lock(mMutex);
        return mMaterialRevision;
    }
    void ReportMaterialSeams(uint64_t hash, uint64_t generation, std::string_view status) {
        std::scoped_lock lock(mMutex);
        if (generation == mGeneration && mPreview && mPreview->NativeHash == hash &&
            mPreviewSeamStatus != status)
            mPreviewSeamStatus = status;
    }
    std::string MaterialSeamStatus(uint64_t hash) const {
        std::scoped_lock lock(mMutex);
        return mPreview && mPreview->NativeHash == hash && !mPreviewSeamStatus.empty()
            ? mPreviewSeamStatus : "Awaiting a native draw with this material";
    }
    void WaitForPendingDumps() {
        std::unique_lock lock(mMutex);
        mIdle.wait(lock, [&] { return !mBuilding && !mRebuildRequested && mPendingDumps == 0U; });
    }
    void WaitForPendingLoads() {
        std::unique_lock lock(mMutex);
        mIdle.wait(lock, [&] { return !mBuilding && !mRebuildRequested && mPendingLoads == 0U; });
    }

  private:
    bool LoadsTexturesLocked() const {
        return mConfiguration.LoadCustomTextures || !mConfiguration.BaseDirectories.empty();
    }
    AzaharTextureResolveResult PollLocked(uint64_t hash) const {
        if (!mConfigured || !LoadsTexturesLocked()) return {};
        if (const auto cached = mReplacementCache.find(hash); cached != mReplacementCache.end()) {
            // Marked as just asked for, so it is the last to be let go (TrimDecodedLocked).
            mReplacementTouched[hash] = std::chrono::steady_clock::now();
            return {AzaharTextureResolveState::Ready, hash, cached->second, true, mPack.UseNewHash};
        }
        if (mFailedLoadHashes.contains(hash)) return {AzaharTextureResolveState::Failed, hash, nullptr, true, mPack.UseNewHash};
        if (!mIndexReady || mPendingLoadGenerations.contains(hash)) return {AzaharTextureResolveState::Pending, hash, nullptr, mIndexReady, mPack.UseNewHash};
        return {AzaharTextureResolveState::Missing, hash, nullptr, true, mPack.UseNewHash};
    }
    // A decode of `texture` for `hash`, unless one is on its way or failed.
    void QueueLoadLocked(uint64_t hash, const IndexedTexture& texture) {
        if (mFailedLoadHashes.contains(hash) || mPendingLoadGenerations.contains(hash)) return;
        mPendingLoadGenerations.emplace(hash, mGeneration);
        LoadJob job;
        job.Hash = hash;
        job.Generation = mGeneration;
        job.Texture = texture;
        mLoadJobs.push_back(std::move(job));
        ++mPendingLoads;
        StartDecodersLocked();
        mWorkAvailable.notify_all();
    }
    // A scene asks for its pictures together and the largest take a good part
    // of a second each to decode, so further threads decode beside the pack
    // worker. Started with the first picture asked for: no pack, no threads.
    void StartDecodersLocked() {
        if (mDecodersStarted) return;
        mDecodersStarted = true;
        const unsigned cores = std::thread::hardware_concurrency();
#if defined(__ANDROID__)
        const unsigned decoders = cores >= 4U ? 1U : 0U;
#else
        const unsigned decoders = cores >= 12U ? 3U : cores >= 8U ? 2U : cores >= 4U ? 1U : 0U;
#endif
        for (unsigned index = 0; index < decoders; ++index) mDecoders.emplace_back([this] { DecoderMain(); });
    }
    // mReplacementCache changed as a whole: its bytes counted again, the
    // times of the pictures that left it dropped.
    void RecountDecodedLocked() {
        mDecodedBytes = 0U;
        for (const auto& [hash, picture] : mReplacementCache) mDecodedBytes += DecodedPictureBytes(*picture);
        std::erase_if(mReplacementTouched, [&](const auto& entry) { return !mReplacementCache.contains(entry.first); });
    }
    void StoreReplacementLocked(uint64_t hash, std::shared_ptr<const AzaharTextureReplacement> picture) {
        if (const auto old = mReplacementCache.find(hash); old != mReplacementCache.end())
            mDecodedBytes -= std::min(mDecodedBytes, DecodedPictureBytes(*old->second));
        mDecodedBytes += DecodedPictureBytes(*picture);
        mReplacementCache.insert_or_assign(hash, std::move(picture));
        const auto now = std::chrono::steady_clock::now();
        mReplacementTouched[hash] = now;
        TrimDecodedLocked(now);
    }
    // Over the budget: the pictures asked for longest ago are let go, none
    // asked for within the grace time (one whose upload waits for a later
    // frame is asked for every frame, so it stays). The renderer's copies on
    // the GPU are its own; a picture let go is decoded again when asked for.
    void TrimDecodedLocked(std::chrono::steady_clock::time_point now) {
        if (mDecodedBytes <= mDecodedBudget) return;
        std::vector<std::pair<std::chrono::steady_clock::time_point, uint64_t>> idle;
        for (const auto& [hash, touched] : mReplacementTouched)
            if (now - touched >= mDecodedGrace) idle.emplace_back(touched, hash);
        std::sort(idle.begin(), idle.end());
        for (const auto& [touched, hash] : idle) {
            if (mDecodedBytes <= mDecodedBudget) break;
            const auto cached = mReplacementCache.find(hash);
            if (cached == mReplacementCache.end()) continue;
            mDecodedBytes -= std::min(mDecodedBytes, DecodedPictureBytes(*cached->second));
            mReplacementCache.erase(cached);
            mReplacementTouched.erase(hash);
            ++mReleasedTextures;
        }
    }
    void RequestRebuildLocked() {
        ++mRebuildSerial;
        mRebuildRequested = true;
        mWorkAvailable.notify_all();
    }
    void Rebuild(const AzaharTexturePackConfiguration& configuration, uint64_t serial,
                 const std::filesystem::path& loadDirectory, const std::filesystem::path& dumpDirectory) {
        PackState pack;
        bool dumpModern = true;
        size_t unsupported = 0;
        std::string error, skipped;
        std::unordered_map<uint64_t, IndexedTexture> index;
        std::unordered_map<uint64_t, IndexedAzaharPbrMaterial> materials;
        try {
            if (configuration.LoadCustomTextures) {
                pack = ReadPackState(loadDirectory / "pack.json", &error);
                if (!error.empty()) throw std::runtime_error(error);
                index = IndexTexturePack(loadDirectory, pack, unsupported, materials, &error);
                if (!error.empty()) throw std::runtime_error(error);
            }
            // Base packs fill the hashes the user's pack leaves, in order.
            for (size_t base = 0; base < configuration.BaseDirectories.size(); ++base) {
                const auto& directory = configuration.BaseDirectories[base];
                const auto basePack = ReadPackState(directory / "pack.json", &error);
                if (!error.empty()) throw std::runtime_error(error);
                if (!configuration.LoadCustomTextures && base == 0) pack = basePack;
                // One resolver hash mode: the user's pack keeps working and the
                // base pack is left out, which F1's texture-pack status reports.
                if (basePack.UseNewHash != pack.UseNewHash) {
                    skipped = "texture pack " + directory.string() +
                              " uses another hash mode than the user's pack; it is not loaded";
                    continue;
                }
                size_t baseUnsupported = 0;
                std::unordered_map<uint64_t, IndexedAzaharPbrMaterial> baseMaterials;
                for (auto& [hash, texture] :
                     IndexTexturePack(directory, basePack, baseUnsupported, baseMaterials, &error))
                    index.try_emplace(hash, std::move(texture));
                if (!error.empty()) throw std::runtime_error(error);
                unsupported += baseUnsupported;
            }
            if (configuration.DumpTextures) {
                const auto dumpPack = ReadPackState(dumpDirectory / "pack.json", &error);
                if (!error.empty()) throw std::runtime_error(error);
                dumpModern = dumpPack.ConfigurationFound ? dumpPack.UseNewHash : true;
                EnsureDumpPack(dumpDirectory, dumpModern);
            }
        } catch (const std::exception& exception) { error = exception.what(); }
        std::scoped_lock lock(mMutex);
        mBuilding = false;
        if (serial == mRebuildSerial) {
            mLastError = error.empty() ? skipped : error;
            if (error.empty() || !mIndexReady) {
                if (!error.empty()) { index.clear(); materials.clear(); }
                if (mIndexReady && pack.UseNewHash != mPack.UseNewHash) {
                    mReplacementCache.clear();
                    mMaterialCache.clear();
                }
                mPack = std::move(pack);
                mIndex = std::move(index);
                mMaterialIndex = std::move(materials);
                mDumpUsesNewHash = dumpModern;
                mUnsupportedFiles = unsupported;
                mIndexReady = true;
                ++mGeneration;
                mPreviewSeamStatus.clear();
                ++mMaterialRevision;
                mFailedLoadHashes.clear();
                mFailedMaterialHashes.clear();
                mPendingLoadGenerations.clear();
                mPendingMaterialGenerations.clear();
                std::erase_if(mReplacementCache, [&](const auto& entry) { return !mIndex.contains(entry.first); });
                RecountDecodedLocked();
                std::erase_if(mMaterialCache, [&](const auto& entry) { return !mMaterialIndex.contains(entry.first); });
                uint64_t firstError = std::numeric_limits<uint64_t>::max();
                for (const auto& [hash, material] : mMaterialIndex) {
                    if (material.Error.empty()) continue;
                    mFailedMaterialHashes.insert(hash);
                    if (hash <= firstError) {
                        firstError = hash;
                        mLastError = "PBR material " + Hex16(hash) + ": " + material.Error;
                    }
                }
            }
        }
        mIdle.notify_all();
    }

    void QueueDump(const AzaharTextureRequest& request, uint64_t hash, uint64_t generation,
                   const std::filesystem::path& directory) {
        if (!IsPowerOfTwo(request.Width) || !IsPowerOfTwo(request.Height)) return;
        if (request.NativeRgba8.size() != static_cast<size_t>(request.Width) * request.Height * 4U) {
            SetError("Azahar texture dump requires decoded RGBA8 bytes");
            return;
        }
        std::scoped_lock lock(mMutex);
        if (generation != mGeneration || !mConfiguration.DumpTextures || !mDumpedHashes.insert(hash).second) return;
        DumpJob job;
        job.Hash = hash;
        job.Width = request.Width;
        job.Height = request.Height;
        job.Destination = directory / MakeAzaharTextureFilename(request.Width, request.Height, hash, request.NativeFormat, request.MipLevel);
        job.Rgba8.assign(request.NativeRgba8.begin(), request.NativeRgba8.end());
        mDumpJobs.push_back(std::move(job));
        ++mPendingDumps;
        mWorkAvailable.notify_all();
    }
    void SetError(std::string error) {
        std::scoped_lock lock(mMutex);
        mLastError = std::move(error);
    }
    void Load(const LoadJob& job) {
        if (job.EditorImage) {
            AzaharImageLoadResult result;
            try { result.Image = DecodeReplacement(job.Texture, 0, 0); }
            catch (const std::exception& exception) { result.Error = exception.what(); }
            job.EditorImage->set_value(std::move(result));
            std::scoped_lock lock(mMutex);
            --mPendingLoads;
            mIdle.notify_all();
            return;
        }
        std::shared_ptr<const AzaharTextureReplacement> replacement;
        std::shared_ptr<const AzaharPbrMaterial> material;
        std::string failure;
        try {
            if (job.Material) {
                auto decoded = std::make_shared<AzaharPbrMaterial>();
                decoded->Identity = job.Identity;
                decoded->Generation = job.Generation;
                decoded->Parameters = job.Material->Parameters;
                if (!job.Texture.Path.empty()) {
                    {
                        std::scoped_lock lock(mMutex);
                        const auto cached = mReplacementCache.find(job.Hash);
                        if (cached != mReplacementCache.end() && cached->second->Generation == job.Generation &&
                            cached->second->SourcePath == job.Texture.Path)
                            decoded->ColorReplacement = cached->second;
                    }
                    if (!decoded->ColorReplacement)
                        decoded->ColorReplacement = DecodeReplacement(job.Texture, job.Hash, job.Generation);
                }
                for (size_t role = 0; role < decoded->Textures.size(); ++role) {
                    if (job.Material->Textures[role].empty()) continue;
                    decoded->Textures[role] = DecodeReplacement(
                        {job.Material->Textures[role], job.Texture.FlipPngFiles}, job.Hash, job.Generation);
                }
                material = std::move(decoded);
            } else {
                replacement = DecodeReplacement(job.Texture, job.Hash, job.Generation);
            }
        } catch (const std::exception& exception) { failure = exception.what(); }
        std::scoped_lock lock(mMutex);
        auto& pending = job.Material ? mPendingMaterialGenerations : mPendingLoadGenerations;
        auto& failed = job.Material ? mFailedMaterialHashes : mFailedLoadHashes;
        const auto found = pending.find(job.Hash);
        if (found != pending.end() && found->second == job.Generation) {
            if (job.Generation == mGeneration && LoadsTexturesLocked()) {
                if (material && material->ColorReplacement && job.Material->BaseColorTexture.empty())
                    StoreReplacementLocked(job.Hash, material->ColorReplacement);
                if (material) mMaterialCache.insert_or_assign(job.Hash, std::move(material));
                if (replacement) StoreReplacementLocked(job.Hash, std::move(replacement));
                if (!failure.empty()) {
                    failed.insert(job.Hash);
                    mLastError = std::move(failure);
                }
            }
            pending.erase(found);
        }
        --mPendingLoads;
        mIdle.notify_all();
    }
    void WorkerMain() {
        for (;;) {
            LoadJob load;
            DumpJob dump;
            AzaharTexturePackConfiguration configuration;
            std::filesystem::path loadDirectory, dumpDirectory;
            uint64_t rebuild = 0;
            bool loading = false;
            {
                std::unique_lock lock(mMutex);
                mWorkAvailable.wait(lock, [&] {
                    return mStopping || mRebuildRequested || !mLoadJobs.empty() || !mDumpJobs.empty();
                });
                if (mRebuildRequested) {
                    rebuild = mRebuildSerial;
                    configuration = mConfiguration;
                    loadDirectory = mLoadDirectory;
                    dumpDirectory = mDumpDirectory;
                    mRebuildRequested = false;
                    mBuilding = true;
                } else if (!mLoadJobs.empty()) {
                    load = std::move(mLoadJobs.front());
                    mLoadJobs.pop_front();
                    // Another generation's picture, or one nobody will draw:
                    // a scene's pictures still queued as the game closes are
                    // not decoded first (seconds, with a large pack).
                    if (!load.EditorImage && (load.Generation != mGeneration || mStopping)) {
                        --mPendingLoads;
                        mIdle.notify_all();
                        continue;
                    }
                    loading = true;
                } else if (!mDumpJobs.empty()) {
                    dump = std::move(mDumpJobs.front());
                    mDumpJobs.pop_front();
                } else if (mStopping) return;
            }
            if (rebuild != 0) { Rebuild(configuration, rebuild, loadDirectory, dumpDirectory); continue; }
            if (loading) { Load(load); continue; }
            bool written = false;
            std::string failure;
            try {
                if (!std::filesystem::exists(dump.Destination)) {
                    WritePng(dump.Destination, dump.Width, dump.Height, dump.Rgba8);
                    written = true;
                }
            } catch (const std::exception& exception) { failure = exception.what(); }
            std::scoped_lock lock(mMutex);
            if (written) ++mDumpedCount;
            if (!failure.empty()) {
                mDumpedHashes.erase(dump.Hash);
                mLastError = std::move(failure);
            }
            --mPendingDumps;
            mIdle.notify_all();
        }
    }
    // A decoder takes decodes only; the index and the dumps stay the pack
    // worker's, which also decodes and finishes what is queued at shutdown.
    void DecoderMain() {
        LowerPackThreadPriority();
        for (;;) {
            LoadJob load;
            {
                std::unique_lock lock(mMutex);
                mWorkAvailable.wait(lock, [&] { return mStopping || !mLoadJobs.empty(); });
                if (mStopping) return;
                load = std::move(mLoadJobs.front());
                mLoadJobs.pop_front();
                if (!load.EditorImage && load.Generation != mGeneration) {
                    --mPendingLoads;
                    mIdle.notify_all();
                    continue;
                }
            }
            Load(load);
        }
    }

    mutable std::mutex mMutex;
    std::condition_variable mWorkAvailable, mIdle;
    std::thread mWorker;
    std::vector<std::thread> mDecoders;
    bool mDecodersStarted = false;
    bool mStopping = false, mConfigured = false, mIndexReady = false;
    bool mRebuildRequested = false, mBuilding = false;
    uint64_t mGeneration = 1U, mRebuildSerial = 0U;
    uint64_t mMaterialRevision = 1U;
    std::optional<AzaharMaterialParameterPreview> mPreview;
    std::string mPreviewSeamStatus;
    AzaharTexturePackConfiguration mConfiguration, mRequested;
    std::vector<std::filesystem::path> mBaseDirectories;
    AzaharTextureHostDefaults mHostDefaults;
    std::filesystem::path mLoadDirectory, mDumpDirectory;
    PackState mPack;
    bool mDumpUsesNewHash = true;
    std::unordered_map<uint64_t, IndexedTexture> mIndex;
    std::unordered_set<uint64_t> mClearFilled;
    std::unordered_map<uint64_t, std::shared_ptr<const PicturePainting>> mPaintings;
    std::unordered_map<uint64_t, IndexedAzaharPbrMaterial> mMaterialIndex;
    std::unordered_map<uint64_t, std::shared_ptr<const AzaharTextureReplacement>> mReplacementCache;
    // When each of mReplacementCache's pictures was last asked for, and what
    // they hold together against the budget (TrimDecodedLocked).
    mutable std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> mReplacementTouched;
    uint64_t mDecodedBytes = 0U;
    uint64_t mDecodedBudget = kDefaultDecodedPictureBudgetBytes;
    std::chrono::steady_clock::duration mDecodedGrace = kDefaultDecodedPictureGrace;
    size_t mReleasedTextures = 0U;
    std::unordered_map<uint64_t, std::shared_ptr<const AzaharPbrMaterial>> mMaterialCache;
    std::unordered_map<uint64_t, uint64_t> mPendingLoadGenerations, mPendingMaterialGenerations;
    std::unordered_set<uint64_t> mFailedLoadHashes, mFailedMaterialHashes, mDumpedHashes;
    std::deque<LoadJob> mLoadJobs;
    std::deque<DumpJob> mDumpJobs;
    size_t mPendingLoads = 0U, mPendingDumps = 0U, mDumpedCount = 0U, mUnsupportedFiles = 0U;
    std::string mLastError;
};

AzaharTexturePackRuntime::AzaharTexturePackRuntime() : mImpl(std::make_unique<Impl>()) {
}

AzaharTexturePackRuntime::~AzaharTexturePackRuntime() = default;

void AzaharTexturePackRuntime::FillClearTexelsOf(std::unordered_set<uint64_t> contentHashes) {
    mImpl->FillClearTexelsOf(std::move(contentHashes));
}

void AzaharTexturePackRuntime::PaintPictures(std::unordered_map<uint64_t, PicturePainting> paintings) {
    mImpl->PaintPictures(std::move(paintings));
}

std::optional<std::vector<uint8_t>> AzaharTexturePackRuntime::PaintNative(uint64_t contentHash,
                                                                          std::span<const uint8_t> rgba8,
                                                                          uint32_t& width, uint32_t& height) const {
    return mImpl->PaintNative(contentHash, rgba8, width, height);
}

AzaharTexturePackRuntime& AzaharTexturePackRuntime::Instance() {
    static AzaharTexturePackRuntime runtime;
    return runtime;
}

void AzaharTexturePackRuntime::Configure(AzaharTexturePackConfiguration configuration) {
    mImpl->Configure(std::move(configuration));
}

void AzaharTexturePackRuntime::SetBaseDirectories(std::vector<std::filesystem::path> directories) {
    mImpl->SetBaseDirectories(std::move(directories));
}

void AzaharTexturePackRuntime::SetHostDefaults(AzaharTextureHostDefaults defaults) {
    mImpl->SetHostDefaults(std::move(defaults));
}

AzaharTextureHostDefaults AzaharTexturePackRuntime::HostDefaults() const {
    return mImpl->HostDefaults();
}

void AzaharTexturePackRuntime::Reload() {
    mImpl->Reload();
}

std::shared_ptr<const AzaharTextureReplacement>
AzaharTexturePackRuntime::ResolveAndMaybeDump(const AzaharTextureRequest& request) {
    return mImpl->ResolveAndMaybeDump(request);
}

AzaharTextureResolveResult
AzaharTexturePackRuntime::ResolveOrQueue(
    const AzaharTextureRequest& request) {
    return mImpl->ResolveOrQueue(request);
}

AzaharTextureResolveResult
AzaharTexturePackRuntime::PollQueued(
    uint64_t nativeHash) const {
    return mImpl->PollQueued(nativeHash);
}

AzaharTextureResolveResult AzaharTexturePackRuntime::PollOrQueue(uint64_t nativeHash) {
    return mImpl->PollOrQueue(nativeHash);
}

void AzaharTexturePackRuntime::SetDecodedPictureBudget(uint64_t bytes, double graceSeconds) {
    mImpl->SetDecodedPictureBudget(bytes, graceSeconds);
}

void AzaharTexturePackRuntime::TrimDecodedPictures() {
    mImpl->TrimDecodedPictures();
}

AzaharMaterialResolveResult AzaharTexturePackRuntime::ResolveMaterialOrQueue(
    uint64_t nativeHash, uint64_t expectedGeneration) {
    return mImpl->ResolveMaterialOrQueue(nativeHash, expectedGeneration);
}

void AzaharTexturePackRuntime::ReportMaterialUploadFailure(
    uint64_t nativeHash, uint64_t generation, std::string error) {
    mImpl->ReportMaterialUploadFailure(nativeHash, generation, std::move(error));
}

AzaharTexturePackStatus AzaharTexturePackRuntime::Snapshot() const {
    return mImpl->Snapshot();
}

uint64_t AzaharTexturePackRuntime::Generation() const {
    return mImpl->Generation();
}

void AzaharTexturePackRuntime::WaitForPendingDumps() {
    mImpl->WaitForPendingDumps();
}

void AzaharTexturePackRuntime::WaitForPendingLoads() {
    mImpl->WaitForPendingLoads();
}

std::vector<AzaharMaterialCatalogEntry> AzaharTexturePackRuntime::MaterialCatalog() const {
    return mImpl->MaterialCatalog();
}

std::future<AzaharImageLoadResult> AzaharTexturePackRuntime::LoadEditorImage(std::filesystem::path path) {
    return mImpl->LoadEditorImage(std::move(path));
}

void AzaharTexturePackRuntime::SetMaterialPreview(std::optional<AzaharMaterialParameterPreview> preview) {
    mImpl->SetMaterialPreview(std::move(preview));
}

void AzaharTexturePackRuntime::ReportMaterialSeams(uint64_t hash, uint64_t generation, std::string_view status) {
    mImpl->ReportMaterialSeams(hash, generation, status);
}
std::string AzaharTexturePackRuntime::MaterialSeamStatus(uint64_t hash) const {
    return mImpl->MaterialSeamStatus(hash);
}

uint64_t AzaharTexturePackRuntime::MaterialRevision() const {
    return mImpl->MaterialRevision();
}

void WriteAzaharTexturePng(const std::filesystem::path& path, uint32_t width,
                          uint32_t height, std::span<const uint8_t> rgba8) {
    WritePng(path, width, height, rgba8);
}

} // namespace Oot3d::Renderer
