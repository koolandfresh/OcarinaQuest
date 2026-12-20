#include "oot3d_top_screen_ui_sheet.h"

#include "oot3d/renderer/pica_texture_decode.h"
#include "oot3d_game_language.h"
#include "oot3d_menu_font.h"
#include "oot3d_top_screen_items_hint.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <string_view>

namespace Oot3dNativeGame {
namespace {

constexpr float kScale = static_cast<float>(kTopScreenUiSheetScale);
constexpr std::uint32_t kSheetWidth = 512U * kTopScreenUiSheetScale;
constexpr std::uint32_t kSheetHeight = 256U * kTopScreenUiSheetScale;

// Straight-alpha colour, 0..1.
struct Colour {
  float R = 0.0F, G = 0.0F, B = 0.0F, A = 0.0F;
};
// A rectangle: of the sheet in layout units, or of a game atlas in texels.
struct Rect {
  float X = 0.0F, Y = 0.0F, Width = 0.0F, Height = 0.0F;
};

constexpr Colour kBlack{0.0F, 0.0F, 0.0F, 1.0F};
constexpr Colour kWhite{1.0F, 1.0F, 1.0F, 1.0F};
// The yellow of the game's own button letters.
constexpr Colour kLabelYellow{1.0F, 0.94F, 0.0F, 1.0F};

std::uint8_t Byte(float value) noexcept {
  return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

Colour Texel(const TopScreenUiSheetPicture &picture, int x, int y) noexcept {
  const std::uint8_t *texel = &picture.Rgba8[(static_cast<std::size_t>(y) * picture.Width + static_cast<std::size_t>(x)) * 4U];
  return {texel[0] / 255.0F, texel[1] / 255.0F, texel[2] / 255.0F, texel[3] / 255.0F};
}

// Bilinear sample at continuous texel coordinates, never reading outside `bounds`
// (a neighbouring picture of the atlas must not bleed in). Interpolated premultiplied.
Colour Sample(const TopScreenUiSheetPicture &picture, const Rect &bounds, float x, float y) noexcept {
  const float left = bounds.X, right = bounds.X + bounds.Width - 1.0F;
  const float top = bounds.Y, bottom = bounds.Y + bounds.Height - 1.0F;
  const float fx = std::clamp(x - 0.5F, left, right), fy = std::clamp(y - 0.5F, top, bottom);
  const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
  const int x1 = std::min(x0 + 1, static_cast<int>(right)), y1 = std::min(y0 + 1, static_cast<int>(bottom));
  const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
  Colour sum;
  const auto add = [&](int sx, int sy, float weight) {
    const Colour c = Texel(picture, sx, sy);
    sum.R += c.R * c.A * weight, sum.G += c.G * c.A * weight, sum.B += c.B * c.A * weight, sum.A += c.A * weight;
  };
  add(x0, y0, (1.0F - tx) * (1.0F - ty));
  add(x1, y0, tx * (1.0F - ty));
  add(x0, y1, (1.0F - tx) * ty);
  add(x1, y1, tx * ty);
  if (sum.A > 0.0F) sum.R /= sum.A, sum.G /= sum.A, sum.B /= sum.A;
  return sum;
}

class Canvas {
public:
  Canvas() {
    mPicture.Width = kSheetWidth, mPicture.Height = kSheetHeight;
    mPicture.Rgba8.assign(static_cast<std::size_t>(kSheetWidth) * kSheetHeight * 4U, 0U);
  }
  // Source over the texel that is there.
  void Over(int x, int y, const Colour &colour) noexcept {
    if (x < 0 || y < 0 || x >= static_cast<int>(kSheetWidth) || y >= static_cast<int>(kSheetHeight) || colour.A <= 0.0F)
      return;
    std::uint8_t *texel = &mPicture.Rgba8[(static_cast<std::size_t>(y) * kSheetWidth + static_cast<std::size_t>(x)) * 4U];
    const float under = texel[3] / 255.0F * (1.0F - colour.A), alpha = colour.A + under;
    texel[0] = Byte((colour.R * colour.A + texel[0] / 255.0F * under) / alpha);
    texel[1] = Byte((colour.G * colour.A + texel[1] / 255.0F * under) / alpha);
    texel[2] = Byte((colour.B * colour.A + texel[2] / 255.0F * under) / alpha);
    texel[3] = Byte(alpha);
  }
  // A game picture's rectangle (texels) stretched over a rectangle of the sheet (units).
  // `crisp` keeps the texels of small pixel art as sharp squares (blended only across their edges)
  // where plain interpolation would blur them at this enlargement.
  void Blit(const TopScreenUiSheetPicture &picture, const Rect &source, const Rect &target, bool mirror = false,
            bool crisp = false) {
    const float enlargeX = std::max(target.Width * kScale / source.Width, 1.0F);
    const float enlargeY = std::max(target.Height * kScale / source.Height, 1.0F);
    const auto snap = [](float texel, float enlarge) {
      const float whole = std::floor(texel), part = texel - whole;
      return whole + 0.5F + std::clamp((part - 0.5F) * enlarge, -0.5F, 0.5F);
    };
    const int x0 = static_cast<int>(std::floor(target.X * kScale)), y0 = static_cast<int>(std::floor(target.Y * kScale));
    const int x1 = static_cast<int>(std::ceil((target.X + target.Width) * kScale));
    const int y1 = static_cast<int>(std::ceil((target.Y + target.Height) * kScale));
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x) {
        float u = ((static_cast<float>(x) + 0.5F) / kScale - target.X) / target.Width;
        const float v = ((static_cast<float>(y) + 0.5F) / kScale - target.Y) / target.Height;
        if (u < 0.0F || u > 1.0F || v < 0.0F || v > 1.0F) continue;
        if (mirror) u = 1.0F - u;
        float sx = source.X + u * source.Width, sy = source.Y + v * source.Height;
        // Sample() interpolates between texel centres, half a texel from the texel's edge.
        if (crisp) sx = snap(sx - 0.5F, enlargeX) + 0.5F, sy = snap(sy - 0.5F, enlargeY) + 0.5F;
        Over(x, y, Sample(picture, source, sx, sy));
      }
  }
  void Fill(const Rect &target, const Colour &colour) {
    const int x0 = static_cast<int>(std::lround(target.X * kScale)), y0 = static_cast<int>(std::lround(target.Y * kScale));
    const int x1 = static_cast<int>(std::lround((target.X + target.Width) * kScale));
    const int y1 = static_cast<int>(std::lround((target.Y + target.Height) * kScale));
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x) Over(x, y, colour);
  }
  // A shape given by its coverage (0..1) at a point of the rectangle (units from its corner):
  // filled, with an edge of `edge` units around it in the edge colour. Shape and edge stay
  // inside the rectangle.
  template <typename Coverage>
  void Stamp(const Rect &target, const Coverage &coverage, const Colour &fill, const Colour &edgeColour, float edge) {
    const int width = static_cast<int>(std::lround(target.Width * kScale));
    const int height = static_cast<int>(std::lround(target.Height * kScale));
    const int originX = static_cast<int>(std::lround(target.X * kScale)), originY = static_cast<int>(std::lround(target.Y * kScale));
    if (width <= 0 || height <= 0) return;
    std::vector<float> shape(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        float sum = 0.0F;
        for (const float dy : {0.25F, 0.75F})
          for (const float dx : {0.25F, 0.75F})
            sum += std::clamp(coverage((static_cast<float>(x) + dx) / kScale, (static_cast<float>(y) + dy) / kScale), 0.0F, 1.0F);
        shape[static_cast<std::size_t>(y) * width + x] = sum * 0.25F;
      }
    const float radius = edge * kScale;
    const int reach = edge > 0.0F ? static_cast<int>(std::ceil(radius + 0.5F)) : 0;
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        const float inside = shape[static_cast<std::size_t>(y) * width + x];
        float around = inside;
        for (int dy = -reach; dy <= reach && around < 1.0F; ++dy)
          for (int dx = -reach; dx <= reach; ++dx) {
            const int sx = x + dx, sy = y + dy;
            if (sx < 0 || sy < 0 || sx >= width || sy >= height) continue;
            const float near = std::clamp(radius + 0.5F - std::sqrt(static_cast<float>(dx * dx + dy * dy)), 0.0F, 1.0F);
            if (near > 0.0F) around = std::max(around, shape[static_cast<std::size_t>(sy) * width + sx] * near);
          }
        Over(originX + x, originY + y, {edgeColour.R, edgeColour.G, edgeColour.B, edgeColour.A * around});
        Over(originX + x, originY + y, {fill.R, fill.G, fill.B, fill.A * inside});
      }
  }
  TopScreenUiSheetPicture Take() { return std::move(mPicture); }

private:
  TopScreenUiSheetPicture mPicture;
};

// The menu's heading font (Fira Sans Condensed Bold, baked coverage): letters for the pieces drawn here.
class HeadingFont {
public:
  HeadingFont() {
    oot3d::ui::UiTextureIdentity identity;
    identity.semantic_name = std::string(Menu::kHeadingFontTexture);
    oot3d::ui::UiTexturePixels pixels;
    const Menu::MenuFontTextureProvider provider(nullptr);
    if (!provider.Resolve(identity, pixels, nullptr)) return;
    mAtlas.Width = pixels.width, mAtlas.Height = pixels.height;
    mAtlas.Rgba8 = std::move(pixels.rgba8);
    if (const auto *capital = Glyph('H'); capital != nullptr && mAtlas.Valid()) mCapHeight = static_cast<float>(capital->Height);
  }
  [[nodiscard]] bool Valid() const noexcept { return mCapHeight > 0.0F; }
  [[nodiscard]] float CapHeight() const noexcept { return mCapHeight; }
  [[nodiscard]] const MenuFontData::MenuGlyphRecord *Glyph(char character) const noexcept {
    const auto &glyphs = MenuFontData::kHeadingAtlas.Glyphs;
    const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(character));
    const auto found = std::lower_bound(glyphs.begin(), glyphs.end(), code,
                                        [](const MenuFontData::MenuGlyphRecord &glyph, std::uint32_t value) {
                                          return glyph.Codepoint < value;
                                        });
    return found != glyphs.end() && found->Codepoint == code ? &*found : nullptr;
  }
  // Coverage of a glyph at a point of its bitmap (font pixels from its corner).
  [[nodiscard]] float Coverage(const MenuFontData::MenuGlyphRecord &glyph, float x, float y) const noexcept {
    if (x < 0.0F || y < 0.0F || x > static_cast<float>(glyph.Width) || y > static_cast<float>(glyph.Height)) return 0.0F;
    const Rect cell{static_cast<float>(glyph.X), static_cast<float>(glyph.Y), static_cast<float>(glyph.Width),
                    static_cast<float>(glyph.Height)};
    return Sample(mAtlas, cell, cell.X + x, cell.Y + y).A;
  }

private:
  TopScreenUiSheetPicture mAtlas;
  float mCapHeight = 0.0F;
};

// A line of letters laid out from a pen at x 0 on a baseline at y 0, in layout units.
struct TextLine {
  struct Placed {
    const MenuFontData::MenuGlyphRecord *Glyph = nullptr;
    float Pen = 0.0F;
  };
  std::vector<Placed> Glyphs;
  float Scale = 1.0F; // units per font pixel
  float InkLeft = 0.0F, InkRight = 0.0F, InkTop = 0.0F, InkBottom = 0.0F;

  [[nodiscard]] float Coverage(const HeadingFont &font, float x, float y) const noexcept {
    float best = 0.0F;
    for (const auto &placed : Glyphs) {
      const float gx = (x - placed.Pen) / Scale - static_cast<float>(placed.Glyph->Left);
      const float gy = y / Scale - static_cast<float>(placed.Glyph->Top);
      best = std::max(best, font.Coverage(*placed.Glyph, gx, gy));
    }
    return best;
  }
};

// Letters whose capitals are `capHeight` units high, `tracking` units apart.
TextLine LayOut(const HeadingFont &font, std::string_view text, float capHeight, float tracking = 0.0F) {
  TextLine line;
  line.Scale = capHeight / font.CapHeight();
  float pen = 0.0F;
  bool first = true;
  for (const char character : text) {
    const auto *glyph = font.Glyph(character);
    if (glyph == nullptr) continue;
    if (glyph->Width != 0U) {
      const float left = pen + static_cast<float>(glyph->Left) * line.Scale;
      const float right = left + static_cast<float>(glyph->Width) * line.Scale;
      const float top = static_cast<float>(glyph->Top) * line.Scale;
      const float bottom = top + static_cast<float>(glyph->Height) * line.Scale;
      line.InkLeft = first ? left : std::min(line.InkLeft, left);
      line.InkRight = first ? right : std::max(line.InkRight, right);
      line.InkTop = first ? top : std::min(line.InkTop, top);
      line.InkBottom = first ? bottom : std::max(line.InkBottom, bottom);
      first = false;
      line.Glyphs.push_back({glyph, pen});
    }
    pen += glyph->Advance * line.Scale + tracking;
  }
  return line;
}

// The line inside a rectangle of the sheet, its ink starting `inkLeft` units from the rectangle's
// left edge and its baseline `baseline` units below the top.
void StampText(Canvas &canvas, const HeadingFont &font, const Rect &target, const TextLine &line, float inkLeft,
               float baseline, const Colour &fill, const Colour &edgeColour, float edge) {
  const float shift = inkLeft - line.InkLeft;
  canvas.Stamp(
      target, [&](float x, float y) { return line.Coverage(font, x - shift, y - baseline); }, fill, edgeColour, edge);
}

// The game's pieces: where each is in its atlas (texels) and where the HUD reads it on the sheet (units).

// hud_all00: the B button's bubble, 46 x 47. Its letter (x 36..44, y 12..20) is filled in from the
// bubble on either side so the same bubble serves every button.
constexpr Rect kBubble{17.0F, 9.0F, 46.0F, 47.0F};
constexpr int kBubbleLetterLeft = 36, kBubbleLetterRight = 44, kBubbleLetterTop = 12, kBubbleLetterBottom = 20;
// menu_top_parts00: Navi, the eye and the camera of the touch screen's view button (without their
// captions) and its button letters.
constexpr Rect kNavi{177.0F, 1.0F, 46.0F, 46.0F};
constexpr Rect kEye{131.0F, 4.0F, 42.0F, 26.0F};
constexpr Rect kCamera{133.0F, 53.0F, 38.0F, 21.0F};
constexpr Rect kLetterX{160.0F, 144.0F, 11.0F, 11.0F};
constexpr Rect kLetterY{160.0F, 160.0F, 11.0F, 11.0F};
constexpr Rect kLetterB{160.0F, 176.0F, 11.0F, 11.0F};
constexpr Rect kLetterII{160.0F, 192.0F, 13.0F, 13.0F};
// message/parts: the text boxes' button glyphs, 16 x 16 cells.
constexpr Rect kGlyphDpad{128.0F, 16.0F, 16.0F, 16.0F};
constexpr std::array<Rect, 4> kGlyphDiscs{{{128.0F, 32.0F, 15.0F, 15.0F},   // A
                                           {144.0F, 32.0F, 15.0F, 15.0F},   // B
                                           {160.0F, 32.0F, 15.0F, 15.0F},   // X
                                           {176.0F, 32.0F, 15.0F, 15.0F}}}; // Y
constexpr Rect kGlyphL{192.0F, 32.0F, 16.0F, 16.0F};
constexpr Rect kGlyphR{208.0F, 32.0F, 16.0F, 16.0F};
constexpr Rect kGlyphArrow{113.0F, 50.0F, 15.0F, 14.0F}; // points right
// menu_okarina_parts00: the dark panel behind the song list, 68 x 40 with 6-texel corners.
constexpr Rect kPanel{144.0F, 216.0F, 68.0F, 40.0F};

bool Sized(const TopScreenUiSheetPicture &picture, std::uint32_t width, std::uint32_t height) noexcept {
  return picture.Valid() && picture.Width == width && picture.Height == height;
}

// The B bubble without its letter: each row of the letter's box is bridged between the
// bubble's texels left and right of the box.
TopScreenUiSheetPicture PlainBubble(const TopScreenUiSheetPicture &hud) {
  TopScreenUiSheetPicture bubble = hud;
  for (int y = kBubbleLetterTop; y <= kBubbleLetterBottom; ++y) {
    const Colour left = Texel(hud, kBubbleLetterLeft - 1, y), right = Texel(hud, kBubbleLetterRight + 1, y);
    for (int x = kBubbleLetterLeft; x <= kBubbleLetterRight; ++x) {
      const float t = static_cast<float>(x - kBubbleLetterLeft + 1) / static_cast<float>(kBubbleLetterRight - kBubbleLetterLeft + 2);
      const float alpha = left.A + (right.A - left.A) * t;
      std::uint8_t *texel = &bubble.Rgba8[(static_cast<std::size_t>(y) * hud.Width + static_cast<std::size_t>(x)) * 4U];
      const auto channel = [&](float a, float b) {
        return alpha > 0.0F ? Byte((a * left.A * (1.0F - t) + b * right.A * t) / alpha) : std::uint8_t{0};
      };
      texel[0] = channel(left.R, right.R), texel[1] = channel(left.G, right.G), texel[2] = channel(left.B, right.B);
      texel[3] = Byte(alpha);
    }
  }
  return bubble;
}

// Signed distance (units, negative inside) of a point from a triangle.
float TriangleDistance(float x, float y, const std::array<std::array<float, 2>, 3> &corners) noexcept {
  float worst = -1.0e9F;
  float area = 0.0F;
  for (std::size_t index = 0; index < 3U; ++index) {
    const auto &a = corners[index], &b = corners[(index + 1U) % 3U];
    area += a[0] * b[1] - b[0] * a[1];
  }
  const float winding = area < 0.0F ? -1.0F : 1.0F;
  for (std::size_t index = 0; index < 3U; ++index) {
    const auto &a = corners[index], &b = corners[(index + 1U) % 3U];
    const float ex = b[0] - a[0], ey = b[1] - a[1];
    const float length = std::max(std::sqrt(ex * ex + ey * ey), 1.0e-6F);
    // Positive on the outer side of the edge.
    worst = std::max(worst, winding * ((x - a[0]) * ey - (y - a[1]) * ex) / length);
  }
  return worst;
}

// The cycle mark: two arrows chasing each other round a circle, for an item a button cycles through.
float CycleCoverage(float x, float y) noexcept {
  constexpr float kCentreX = 21.0F, kCentreY = 20.0F, kRadius = 9.6F, kHalfStroke = 2.2F;
  constexpr float kPi = 3.14159265F;
  const float px = x - kCentreX, py = y - kCentreY;
  const float distance = std::sqrt(px * px + py * py), angle = std::atan2(py, px);
  float best = 1.0e9F;
  // Each arrow: an arc of 105 degrees ending in a head that points on along the circle.
  for (const float start : {-160.0F * kPi / 180.0F, 20.0F * kPi / 180.0F}) {
    const float span = 105.0F * kPi / 180.0F, middle = start + span * 0.5F, end = start + span;
    float off = angle - middle;
    while (off > kPi) off -= 2.0F * kPi;
    while (off < -kPi) off += 2.0F * kPi;
    const float arc = std::max(std::abs(distance - kRadius) - kHalfStroke, (std::abs(off) - span * 0.5F) * distance);
    const float nx = std::cos(end), ny = std::sin(end), tx = -ny, ty = nx;
    const float bx = kCentreX + nx * kRadius, by = kCentreY + ny * kRadius;
    const float head = TriangleDistance(x, y,
                                        {{{bx + nx * 5.4F, by + ny * 5.4F},
                                          {bx - nx * 5.4F, by - ny * 5.4F},
                                          {bx + tx * 7.0F, by + ty * 7.0F}}});
    best = std::min(best, std::min(arc, head));
  }
  return 0.5F - best * kScale;
}

float DiscCoverage(float x, float y, float centreX, float centreY, float radius) noexcept {
  const float dx = x - centreX, dy = y - centreY;
  return 0.5F - (std::sqrt(dx * dx + dy * dy) - radius) * kScale;
}

} // namespace

bool DecodeTopScreenUiSheetCtxb(std::span<const std::uint8_t> file, TopScreenUiSheetPicture *picture) {
  constexpr std::size_t kHeaderSize = 0x48U;
  if (picture == nullptr || file.size() <= kHeaderSize || std::memcmp(file.data(), "ctxb", 4U) != 0) return false;
  const auto half = [&](std::size_t at) { return static_cast<std::uint16_t>(file[at] | (file[at + 1U] << 8U)); };
  const std::uint16_t width = half(0x2CU), height = half(0x2EU), rawFormat = half(0x30U), rawType = half(0x32U);
  // The CTXB's GL format and data type as the PICA format number the decoder takes.
  struct Format {
    std::uint16_t RawFormat, RawType;
    std::uint8_t Pica;
  };
  constexpr std::array<Format, 13> kFormats{{{0x6752U, 0x1401U, 0U}, {0x6754U, 0x1401U, 1U}, {0x6752U, 0x8034U, 2U},
                                             {0x6754U, 0x8363U, 3U}, {0x6752U, 0x8033U, 4U}, {0x6758U, 0x1401U, 5U},
                                             {0x6757U, 0x1401U, 7U}, {0x6756U, 0x1401U, 8U}, {0x6758U, 0x6760U, 9U},
                                             {0x6757U, 0x6761U, 10U}, {0x6756U, 0x6761U, 11U}, {0x675AU, 0x0000U, 12U},
                                             {0x675BU, 0x0000U, 13U}}};
  const auto format = std::find_if(kFormats.begin(), kFormats.end(), [&](const Format &candidate) {
    return candidate.RawFormat == rawFormat && candidate.RawType == rawType;
  });
  if (format == kFormats.end() || width == 0U || height == 0U || width > 1024U || height > 1024U) return false;
  TopScreenUiSheetPicture decoded;
  if (!Oot3d::Renderer::DecodePicaTextureRgba8(format->Pica, width, height, file.subspan(kHeaderSize), decoded.Rgba8,
                                               nullptr))
    return false;
  decoded.Width = width, decoded.Height = height;
  if (!decoded.Valid()) return false;
  *picture = std::move(decoded);
  return true;
}

TopScreenUiSheetSources ReadTopScreenUiSheetSources(const std::filesystem::path &romfs, std::uint64_t offset,
                                                    std::uint64_t size, const std::vector<std::string> &languageFolders) {
  TopScreenUiSheetSources sources;
  const auto read = [&](const std::string &directory, const char *name, TopScreenUiSheetPicture *picture) {
    const auto file = ReadOot3dRomFsFile(romfs, offset, size, directory, name);
    return !file.empty() && DecodeTopScreenUiSheetCtxb(file, picture);
  };
  // The pieces taken are the same in every language's folder: the first folder that has the file serves.
  const auto readMenu = [&](const char *name, TopScreenUiSheetPicture *picture) {
    for (const auto &folder : languageFolders)
      if (read(folder, name, picture)) return;
  };
  readMenu("hud_all00.ctxb", &sources.Hud);
  readMenu("menu_top_parts00.ctxb", &sources.TouchParts);
  readMenu("menu_okarina_parts00.ctxb", &sources.OcarinaParts);
  (void)read("message", "parts.ctxb", &sources.MessageParts);
  return sources;
}

TopScreenUiSheet ComposeTopScreenUiSheet(const TopScreenUiSheetSources &sources) {
  TopScreenUiSheet sheet;
  Canvas canvas;
  const bool hud = Sized(sources.Hud, 256U, 256U), touch = Sized(sources.TouchParts, 512U, 256U);
  const bool message = Sized(sources.MessageParts, 256U, 128U), ocarina = Sized(sources.OcarinaParts, 512U, 256U);
  if (!hud) sheet.Missing.emplace_back("hud_all00.ctxb");
  if (!touch) sheet.Missing.emplace_back("menu_top_parts00.ctxb");
  if (!message) sheet.Missing.emplace_back("message/parts.ctxb");
  if (!ocarina) sheet.Missing.emplace_back("menu_okarina_parts00.ctxb");
  const auto game = [&](const TopScreenUiSheetPicture &picture, const Rect &source, const Rect &target, bool mirror = false,
                        bool crisp = false) {
    canvas.Blit(picture, source, target, mirror, crisp);
    ++sheet.GamePieces;
  };

  // From the game.
  if (hud) {
    // The base under the A button (rect 97,3,48,48) and under each item button (rect 148,3,48,48).
    const auto bubble = PlainBubble(sources.Hud);
    game(bubble, kBubble, {99.0F, 5.0F, 44.0F, 44.0F});
    game(bubble, kBubble, {150.0F, 5.0F, 44.0F, 44.0F});
  }
  if (touch) {
    // The view icons: Navi (199,3,48,48), the eye (451,73,48,32) and the camera (320,198,36,21).
    game(sources.TouchParts, kNavi, {201.5F, 3.5F, 43.0F, 43.0F});
    game(sources.TouchParts, kEye, {455.0F, 77.0F, 40.0F, 24.8F});
    game(sources.TouchParts, kCamera, {321.0F, 199.0F, 34.0F, 18.8F});
    // The item buttons' letters, 16 x 16 rects with the letter's ink at x 2..13, y 3..14:
    // X (207,227), Y (226,227), B (363,225) and II (188,227).
    game(sources.TouchParts, kLetterX, {209.0F, 230.0F, 11.0F, 11.0F}, false, true);
    game(sources.TouchParts, kLetterY, {228.0F, 230.0F, 11.0F, 11.0F}, false, true);
    game(sources.TouchParts, kLetterB, {365.0F, 228.0F, 11.0F, 11.0F}, false, true);
    game(sources.TouchParts, kLetterII, {189.5F, 229.0F, 13.0F, 13.0F}, false, true);
  }
  if (message) {
    // The D-pad cross (385,108,29,29).
    game(sources.MessageParts, kGlyphDpad, {387.0F, 110.0F, 26.0F, 26.0F}, false, true);
    // The legends' button discs, 32 x 32 at y 89 with the disc's ink at 3..29: A 46, B 81, X 116, Y 151.
    constexpr std::array<float, 4> kDiscX{46.0F, 81.0F, 116.0F, 151.0F};
    for (std::size_t index = 0; index < kDiscX.size(); ++index)
      game(sources.MessageParts, kGlyphDiscs[index], {kDiscX[index] + 3.0F, 92.0F, 26.0F, 26.0F});
    // The Ocarina's page arrow (48,124,26,26), pointing right; the left one is drawn mirrored.
    game(sources.MessageParts, kGlyphArrow, {48.5F, 125.5F, 25.0F, 23.3F});
    // The pause pages' tab hints, 37 x 28: an arrow and the L key (462,108), the R key and an arrow
    // (240,117). The key's letter is centred where the hints' code expects it (x 24.25 or 13.25, y 13.35).
    game(sources.MessageParts, kGlyphArrow, {464.0F, 116.35F, 10.7F, 10.0F}, true);
    game(sources.MessageParts, kGlyphL, {476.25F, 111.35F, 20.0F, 20.0F}, false, true);
    game(sources.MessageParts, kGlyphR, {243.25F, 120.35F, 20.0F, 20.0F}, false, true);
    game(sources.MessageParts, kGlyphArrow, {264.5F, 125.35F, 10.7F, 10.0F});
  }
  if (ocarina) {
    // The legends' panel (375,38,128,32), drawn in nine slices: corners 12 x 6, edges and middle one
    // texel of the game's panel each, so that any stretch of them is even.
    const float left = kPanel.X, top = kPanel.Y, right = kPanel.X + kPanel.Width - 12.0F, bottom = kPanel.Y + kPanel.Height - 6.0F;
    const float middleX = kPanel.X + kPanel.Width * 0.5F, middleY = kPanel.Y + 14.0F;
    const std::array<Rect, 3> sourceColumns{{{left, 0.0F, 12.0F, 0.0F}, {middleX, 0.0F, 1.0F, 0.0F}, {right, 0.0F, 12.0F, 0.0F}}};
    const std::array<Rect, 3> sourceRows{{{0.0F, top, 0.0F, 6.0F}, {0.0F, middleY, 0.0F, 1.0F}, {0.0F, bottom, 0.0F, 6.0F}}};
    constexpr std::array<Rect, 3> kTargetColumns{{{375.0F, 0.0F, 12.0F, 0.0F}, {387.0F, 0.0F, 104.0F, 0.0F}, {491.0F, 0.0F, 12.0F, 0.0F}}};
    constexpr std::array<Rect, 3> kTargetRows{{{0.0F, 38.0F, 0.0F, 6.0F}, {0.0F, 44.0F, 0.0F, 20.0F}, {0.0F, 64.0F, 0.0F, 6.0F}}};
    for (std::size_t row = 0; row < 3U; ++row)
      for (std::size_t column = 0; column < 3U; ++column)
        canvas.Blit(sources.OcarinaParts,
                    {sourceColumns[column].X, sourceRows[row].Y, sourceColumns[column].Width, sourceRows[row].Height},
                    {kTargetColumns[column].X, kTargetRows[row].Y, kTargetColumns[column].Width, kTargetRows[row].Height});
    ++sheet.GamePieces;
  }

  // Drawn here: the game has no picture of these.
  // The dark square behind the tab hints and the D-pad picker's dimmer (401,196,18,18).
  canvas.Fill({401.0F, 196.0F, 18.0F, 18.0F}, {0.0F, 0.0F, 0.0F, 0.66F});
  ++sheet.DrawnPieces;
  // The cycle mark (320,3,40,40).
  canvas.Stamp({320.0F, 3.0F, 40.0F, 40.0F}, CycleCoverage, {1.0F, 0.86F, 0.12F, 1.0F}, {0.12F, 0.09F, 0.0F, 1.0F}, 1.2F);
  ++sheet.DrawnPieces;
  const HeadingFont font;
  if (font.Valid()) {
    // The shoulder buttons' labels, 16 x 16 with the ink at x 0..15, y 4..13: ZR (47,231), ZL (245,227).
    struct Label {
      const char *Text;
      float X, Y;
    };
    for (const auto &[text, x, y] : {Label{"ZR", 47.0F, 231.0F}, Label{"ZL", 245.0F, 227.0F}}) {
      auto line = LayOut(font, text, 7.6F);
      constexpr float kEdge = 1.0F;
      if (const float width = line.InkRight - line.InkLeft; width + 2.0F * kEdge > 16.0F)
        line = LayOut(font, text, 7.6F * (16.0F - 2.0F * kEdge) / width);
      const float capital = font.CapHeight() * line.Scale;
      StampText(canvas, font, {x, y, 16.0F, 16.0F}, line, 8.0F - (line.InkRight - line.InkLeft) * 0.5F, 9.0F + capital * 0.5F,
                kLabelYellow, kBlack, kEdge);
      ++sheet.DrawnPieces;
    }
    // The item hint's word (277,222,64,16), its ink ending at x 63 and centred on y 9.
    {
      constexpr float kEdge = 1.1F;
      auto line = LayOut(font, "SELECT", 9.4F, 0.7F);
      if (const float width = line.InkRight - line.InkLeft; width + 2.0F * kEdge > 61.0F)
        line = LayOut(font, "SELECT", 9.4F * (61.0F - 2.0F * kEdge) / width, 0.7F);
      const float capital = font.CapHeight() * line.Scale;
      StampText(canvas, font, {277.0F, 222.0F, 64.0F, 16.0F}, line, 63.0F - kEdge - (line.InkRight - line.InkLeft),
                9.0F + capital * 0.5F, kLabelYellow, kBlack, kEdge);
      ++sheet.DrawnPieces;
    }
    // Its question mark (344,222,16,16): a blue disc with the mark in white.
    {
      const Rect target{344.0F, 222.0F, 16.0F, 16.0F};
      canvas.Stamp(
          target, [](float x, float y) { return DiscCoverage(x, y, 8.0F, 8.0F, 6.2F); }, {0.16F, 0.42F, 0.92F, 1.0F},
          {0.02F, 0.05F, 0.2F, 1.0F}, 0.8F);
      const auto line = LayOut(font, "?", 7.4F);
      const float capital = font.CapHeight() * line.Scale;
      StampText(canvas, font, target, line, 8.0F - (line.InkRight - line.InkLeft) * 0.5F, 8.0F + capital * 0.5F, kWhite, kBlack, 0.0F);
      ++sheet.DrawnPieces;
    }
    // The legends' letters, white with a dark edge, each in the cell the legends read. A capital's
    // cell is 25 units high: the letter and two units of edge above and below. The letters share
    // the line's baseline.
    constexpr float kEdge = 2.0F, kBaseline = 26.0F, kCapital = 20.0F;
    for (const auto &box : TopScreenLegendGlyphBoxes()) {
      const char text[2] = {box.Character, '\0'};
      const float baseline = kBaseline - box.OffsetY;
      float capital = kCapital;
      auto line = LayOut(font, text, capital);
      if (line.Glyphs.empty()) continue;
      // A letter taller, deeper or wider than its cell allows is drawn smaller. A round letter's
      // small overshoot of the baseline is not a descender.
      constexpr float kOvershoot = 1.0F;
      float fit = 1.0F;
      if (-line.InkTop > 0.0F) fit = std::min(fit, (baseline - kEdge) / -line.InkTop);
      if (line.InkBottom > kOvershoot)
        fit = std::min(fit, std::max(box.Height - baseline - kEdge, 0.0F) / line.InkBottom);
      fit = std::min(fit, (box.Width - 2.0F * kEdge) / (line.InkRight - line.InkLeft));
      if (fit < 1.0F) {
        capital *= std::max(fit, 0.5F);
        line = LayOut(font, text, capital);
      }
      StampText(canvas, font, {box.X, box.Y, box.Width, box.Height}, line,
                (box.Width - (line.InkRight - line.InkLeft)) * 0.5F, baseline, kWhite, {0.04F, 0.04F, 0.07F, 1.0F}, kEdge);
    }
    ++sheet.DrawnPieces;
  }
  sheet.Picture = canvas.Take();
  return sheet;
}

} // namespace Oot3dNativeGame
