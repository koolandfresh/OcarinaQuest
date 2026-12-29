#include "oot3d_vr_staff_notes.h"

#include "oot3d/renderer/azahar_texture_pack.h"
#include "oot3d_menu_button_glyphs.h"
#include "oot3d_native_pica_submission.h"
#include "oot3d_vr_romfs_files.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <unordered_map>
#include <vector>

namespace Oot3dNativeGame {
namespace {

using Menu::ButtonGlyphIcon;

// The notes' sprite models, in the game's order: L, R, Y, X, A
constexpr uint32_t kFirstNoteModel = 0x96U;
constexpr std::array<ButtonGlyphIcon, 5> kNotes{ButtonGlyphIcon::VrButtonA, ButtonGlyphIcon::VrStickDown,
                                                ButtonGlyphIcon::VrStickRight, ButtonGlyphIcon::VrStickLeft,
                                                ButtonGlyphIcon::VrStickUp};
// The ring and the marks, near white (the game darkens the notes still to be played); the cap is black
constexpr std::array<float, 3> kShell{0.97F, 0.98F, 1.0F};
// The sheet is drawn at this many times its own size, or at a texture pack's
constexpr uint32_t kSheetScale = 4U;

struct Cell {
    float X = 0.0F, Y = 0.0F, Width = 0.0F, Height = 0.0F;   // of the sheet's width and height
};

bool gPainted = false;

// One note over its whole cell: the glyph's picture averaged over each texel
void PaintNote(std::span<uint8_t> rgba8, uint32_t width, uint32_t height, const Cell &cell, ButtonGlyphIcon icon) {
    const int left = static_cast<int>(std::lround(cell.X * static_cast<float>(width)));
    const int top = static_cast<int>(std::lround(cell.Y * static_cast<float>(height)));
    const int across = static_cast<int>(std::lround(cell.Width * static_cast<float>(width)));
    const int down = static_cast<int>(std::lround(cell.Height * static_cast<float>(height)));
    if (across <= 0 || down <= 0) return;
    const auto &atlas = Menu::ButtonGlyphAtlasForCell(static_cast<uint32_t>(std::max(across, down)));
    const int size = atlas.Cell, index = static_cast<int>(icon);
    const int glyphLeft = index % Menu::kButtonGlyphIconsPerRow * size, glyphTop = index / Menu::kButtonGlyphIconsPerRow * size;
    const float stepX = static_cast<float>(size) / static_cast<float>(across);
    const float stepY = static_cast<float>(size) / static_cast<float>(down);
    for (int y = 0; y < down; ++y)
        for (int x = 0; x < across; ++x) {
            const float fromX = static_cast<float>(x) * stepX, toX = fromX + stepX;
            const float fromY = static_cast<float>(y) * stepY, toY = fromY + stepY;
            float light = 0.0F, alpha = 0.0F, area = 0.0F;
            for (int v = static_cast<int>(fromY); v < size && static_cast<float>(v) < toY - 1.0e-3F; ++v)
                for (int u = static_cast<int>(fromX); u < size && static_cast<float>(u) < toX - 1.0e-3F; ++u) {
                    const float share = (std::min(toX, static_cast<float>(u + 1)) - std::max(fromX, static_cast<float>(u))) *
                                        (std::min(toY, static_cast<float>(v + 1)) - std::max(fromY, static_cast<float>(v)));
                    const uint8_t *texel = atlas.Rgba8.data() +
                        (static_cast<size_t>(glyphTop + v) * atlas.Width + static_cast<size_t>(glyphLeft + u)) * 4U;
                    const float covered = share * static_cast<float>(texel[3]);
                    light += covered * static_cast<float>(texel[0]);
                    alpha += covered;
                    area += share;
                }
            uint8_t *out = rgba8.data() + (static_cast<size_t>(top + y) * width + static_cast<size_t>(left + x)) * 4U;
            const float shade = alpha > 0.0F ? light / alpha : 0.0F;
            for (int channel = 0; channel < 3; ++channel)
                out[channel] = static_cast<uint8_t>(std::lround(std::clamp(shade * kShell[static_cast<size_t>(channel)], 0.0F, 255.0F)));
            out[3] = static_cast<uint8_t>(std::lround(std::clamp(area > 0.0F ? alpha / area : 0.0F, 0.0F, 255.0F)));
        }
}

float GetFloat(std::span<const uint8_t> bytes, size_t at) { return std::bit_cast<float>(VrRomFs::Get32(bytes, at)); }

} // namespace

bool PaintVrStaffNotes(const NativeA32RomFsOverlay::BaseReader &read, uint64_t viewSize) {
    using namespace VrRomFs;
    Files romfs{read, viewSize, 0U, {}, {}};
    if (!romfs.Open()) return false;
    const auto load = [&](std::u16string_view name, std::vector<uint8_t> &bytes) {
        const auto file = romfs.Find({u"message", name});
        return file && file->second <= 1024U * 1024U && romfs.ReadBytes(file->first, static_cast<size_t>(file->second), bytes);
    };
    std::vector<uint8_t> sheet, sprites;
    if (!load(u"parts.ctxb", sheet) || !load(u"sprite.qsp", sprites)) return false;
    // A CTXB holding one texture (its chunk at the offset at +0x10, the data at the offset at +0x14)
    const size_t chunk = Get32(sheet, 0x10);
    if (sheet.size() < 0x48U || std::memcmp(sheet.data(), "ctxb", 4U) != 0 || chunk > sheet.size() - 0x30U ||
        std::memcmp(sheet.data() + chunk, "tex ", 4U) != 0)
        return false;
    const uint32_t size = Get32(sheet, chunk + 0x0CU), width = Get16(sheet, chunk + 0x14U), height = Get16(sheet, chunk + 0x16U);
    const size_t data = static_cast<size_t>(Get32(sheet, 0x14)) + Get32(sheet, chunk + 0x1CU);
    if (width == 0U || height == 0U || size == 0U || data > sheet.size() || size > sheet.size() - data) return false;
    std::array<Cell, kNotes.size()> cells;
    for (uint32_t note = 0; note < cells.size(); ++note) {
        // The record's number, then its place in the sheet at +0x14 and its size there, in texels
        const size_t record = (kFirstNoteModel + note) * size_t{40U};
        if (record + 40U > sprites.size() || sprites[record] != kFirstNoteModel + note) return false;
        const float x = GetFloat(sprites, record + 0x14U), y = GetFloat(sprites, record + 0x18U);
        const float across = GetFloat(sprites, record + 0x1CU), down = GetFloat(sprites, record + 0x20U);
        if (!(x >= 0.0F && y >= 0.0F && across > 0.0F && down > 0.0F && x + across <= static_cast<float>(width) &&
              y + down <= static_cast<float>(height)))
            return false;
        cells[note] = {x / static_cast<float>(width), y / static_cast<float>(height), across / static_cast<float>(width),
                       down / static_cast<float>(height)};
    }
    // The sheet's other pictures, a note's size or smaller each: they lie edge to edge
    std::vector<std::array<uint32_t, 4>> pictures;
    for (size_t record = 0; record + 40U <= sprites.size(); record += 40U) {
        const float x = GetFloat(sprites, record + 0x14U), y = GetFloat(sprites, record + 0x18U);
        const float across = GetFloat(sprites, record + 0x1CU), down = GetFloat(sprites, record + 0x20U);
        if (x >= 0.0F && y >= 0.0F && across >= 1.0F && down >= 1.0F && across <= cells[0].Width * static_cast<float>(width) &&
            down <= cells[0].Height * static_cast<float>(height) && x + across <= static_cast<float>(width) &&
            y + down <= static_cast<float>(height))
            pictures.push_back({static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(across),
                                static_cast<uint32_t>(down)});
    }
    std::unordered_map<uint64_t, ::Oot3d::Renderer::PicturePainting> paintings;
    paintings[HashOot3dPicaSnapshot(std::span<const uint8_t>(sheet).subspan(data, size))] = {
        kSheetScale, std::move(pictures), [cells](std::span<uint8_t> rgba8, uint32_t pictureWidth, uint32_t pictureHeight) {
            for (size_t note = 0; note < cells.size(); ++note)
                PaintNote(rgba8, pictureWidth, pictureHeight, cells[note], kNotes[note]);
        }};
    ::Oot3d::Renderer::AzaharTexturePackRuntime::Instance().PaintPictures(std::move(paintings));
    gPainted = true;
    return true;
}

bool VrStaffNotesPainted() { return gPainted; }

} // namespace Oot3dNativeGame
