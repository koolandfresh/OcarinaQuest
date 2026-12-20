#include "oot3d_native_font_upscale.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// The test font is made here from simple geometric shapes; no font data is stored in the
// repository. The expected output comes from an independent Python implementation of the same
// generator, run on the same shapes; one coverage level of difference is allowed for rounding.

using namespace Oot3dNativeGame;
namespace {

void Check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

using Shape = std::function<bool(double, double)>;

bool Rect(double x, double y, double x0, double y0, double x1, double y1) { return x0 <= x && x < x1 && y0 <= y && y < y1; }
bool Ring(double x, double y, double cx, double cy, double r0, double r1) {
    const double d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
    return r0 * r0 <= d && d < r1 * r1;
}
// The stripe |a x + b y + c| < w.
bool Band(double x, double y, double a, double b, double c, double w) { return std::fabs(a * x + b * y + c) < w; }

// Every coordinate below is a multiple of 1/16 and every sample point a multiple of 1/32, so the
// tests are exact in floating point and give the same coverage wherever they run.
std::vector<Shape> Shapes() {
    return {
        // Stems and a bar at fractional positions.
        [](double x, double y) { return Rect(x, y, 4.0, 4.0, 5.625, 13.0) || Rect(x, y, 9.875, 4.0, 11.5, 13.0) || Rect(x, y, 5.0, 7.5, 10.0, 9.0); },
        // A ring.
        [](double x, double y) { return Ring(x, y, 8.0, 9.25, 2.25, 3.75); },
        // Two diagonal strokes cut level at top and bottom.
        [](double x, double y) { return 6.0 <= y && y < 13.0 && (Band(x, y, 1.0, -0.375, -3.5, 0.8125) || Band(x, y, 1.0, 0.375, -12.5, 0.8125)); },
        // An open ring.
        [](double x, double y) { return Ring(x, y, 8.0, 9.25, 2.25, 3.75) && !(x > 8.5 && std::fabs(y - 9.25) < x - 8.5); },
        // A stem with a square dot.
        [](double x, double y) { return Rect(x, y, 7.0, 6.0, 8.5, 13.0) || Rect(x, y, 7.0, 3.5, 8.5, 5.0); },
        // A ring with a bar and an opening.
        [](double x, double y) { return (Ring(x, y, 8.0, 9.25, 2.25, 3.75) && !Rect(x, y, 8.0, 9.75, 12.0, 10.5)) || Rect(x, y, 5.0, 8.75, 11.0, 9.75); },
        // A bowl on a stem.
        [](double x, double y) { return Rect(x, y, 4.5, 3.0, 6.0, 13.0) || Ring(x, y, 8.25, 9.75, 1.75, 3.25); },
    };
}

// A QBF font of the shapes, each rasterised with 16 x 16 samples per pixel, followed by one cell
// of a single flat value.
std::vector<std::uint8_t> TestFont(std::uint32_t* glyphs) {
    const auto shapes = Shapes();
    const std::uint32_t count = static_cast<std::uint32_t>(shapes.size()) + 1;
    *glyphs = count;
    std::vector<std::uint8_t> font = {'Q', 'B', 'F', '1'};
    const auto u16 = [&](std::uint32_t v) { font.push_back(static_cast<std::uint8_t>(v & 255U)); font.push_back(static_cast<std::uint8_t>(v >> 8U)); };
    u16(count); u16(count); u16(0x41); u16(0);
    for (const std::uint8_t byte : {4, 16, 16, 2}) font.push_back(byte);
    for (std::uint32_t i = 0; i < count; ++i) {
        u16(0x41 + i); u16(i);
        for (const std::uint8_t byte : {4, 9, 0, 0}) font.push_back(byte);
    }
    for (std::uint32_t glyph = 0; glyph < count; ++glyph) {
        std::uint8_t levels[256];
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) {
                if (glyph + 1 == count) { levels[y * 16 + x] = 5; continue; }
                int inside = 0;
                for (int sy = 0; sy < 16; ++sy)
                    for (int sx = 0; sx < 16; ++sx) inside += shapes[glyph](x + (sx + 0.5) / 16, y + (sy + 0.5) / 16);
                levels[y * 16 + x] = static_cast<std::uint8_t>((inside * 15 + 128) / 256);
            }
        for (int i = 0; i < 256; i += 2) font.push_back(static_cast<std::uint8_t>((levels[i] << 4U) | levels[i + 1]));
    }
    return font;
}

const char* const kExpected =
#include "oot3d_native_font_upscale_tests_expected.inc"
    ;

int Hex(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

} // namespace

int main() {
    try {
        std::uint32_t glyphs = 0;
        const auto font = TestFont(&glyphs);
        std::string error;
        const auto started = std::chrono::steady_clock::now();
        const auto out = UpscaleQbfFont(font, 64, &error);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        Check(!out.empty(), "generation failed: " + error);
        const std::size_t directory = 16 + glyphs * 8;
        Check(out.size() == directory + glyphs * 2048, "64 x 64 cells of 4-bit coverage");
        Check(out[13] == 64 && out[14] == 64, "cell size in the header");
        for (std::size_t i = 0; i < directory; ++i)
            Check(i == 13 || i == 14 || out[i] == font[i], "header, characters and metrics copied unchanged");

        // Within one level of the reference everywhere.
        const std::string expected = kExpected;
        Check(expected.size() == glyphs * 4096, "reference size");
        int worst = 0;
        std::size_t differing = 0;
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const int level = (i & 1U) ? out[directory + i / 2] & 15 : out[directory + i / 2] >> 4;
            const int difference = std::abs(level - Hex(expected[i]));
            worst = std::max(worst, difference);
            differing += difference != 0;
        }
        std::printf("font upscale: %zu of %zu pixels differ from the reference, largest difference %d level(s), %.0f ms\n",
                    differing, expected.size(), worst, ms);
        Check(worst <= 1, "output within one level of the reference");

        // The flat cell is copied; a drawn glyph keeps the ink of its source within a tenth.
        for (std::size_t i = 0; i < 2048; ++i) Check(out[directory + (glyphs - 1) * 2048 + i] == 0x55, "flat cell copied");
        for (std::uint32_t glyph = 0; glyph + 1 < glyphs; ++glyph) {
            double source = 0.0, drawn = 0.0;
            for (std::size_t i = 0; i < 128; ++i) source += (font[directory + glyph * 128 + i] >> 4) + (font[directory + glyph * 128 + i] & 15);
            for (std::size_t i = 0; i < 2048; ++i) drawn += (out[directory + glyph * 2048 + i] >> 4) + (out[directory + glyph * 2048 + i] & 15);
            Check(std::fabs(drawn / 16 / source - 1) < 0.1, "ink of glyph " + std::to_string(glyph) + " kept");
        }

        Check(UpscaleQbfFont(font, 64, &error) == out, "the same input gives the same output");
        Check(UpscaleQbfFont(font, 96, &error).size() == directory + glyphs * 4608, "96 x 96 cells");

        // Malformed input is refused, not drawn.
        for (const std::size_t offset : {std::size_t{0}, std::size_t{12}, std::size_t{13}, std::size_t{14}, std::size_t{15}}) {
            auto bad = font;
            bad[offset] = 255;
            Check(UpscaleQbfFont(bad, 64, &error).empty() && !error.empty(), "reject malformed header");
        }
        Check(UpscaleQbfFont(std::span(font).first(font.size() - 1), 64, &error).empty(), "reject truncation");
        Check(UpscaleQbfFont(font, 40, &error).empty(), "reject a cell that is not a multiple of 16");
        auto absent = font;
        absent[18] = 200;
        Check(UpscaleQbfFont(absent, 64, &error).empty(), "reject a character without a glyph");
        std::cout << "oot3d_native_font_upscale_tests: ok\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
