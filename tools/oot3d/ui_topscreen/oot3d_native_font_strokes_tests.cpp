#include "oot3d_native_font_strokes.h"
#include "oot3d_native_font_upscale.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace Oot3dNativeGame;

namespace {

void Check(bool value, const std::string& what) {
    if (!value) throw std::runtime_error(what);
}

using Shape = std::function<bool(double, double)>;
Shape Bar(double x0, double y0, double x1, double y1) {
    return [=](double x, double y) { return x0 <= x && x < x1 && y0 <= y && y < y1; };
}
Shape Either(Shape a, Shape b) {
    return [=](double x, double y) { return a(x, y) || b(x, y); };
}
Shape Ring(double left, double top, double right, double bottom) {
    return [=](double x, double y) {
        const auto inside = [&](double pen) {
            const double u = (2 * x - left - right) / (right - left - 2 * pen), v = (2 * y - top - bottom) / (bottom - top - 2 * pen);
            return u * u + v * v < 1.0;
        };
        return inside(0.0) && !inside(1.5);
    };
}
// A slanted stroke between two heights.
Shape Slant(double from, double to, double top, double bottom) {
    return [=](double x, double y) { return top <= y && y < bottom && std::fabs(x - from - (to - from) * (y - top) / (bottom - top)) < 0.9; };
}

// A few letters of plain geometry: stems of 1.5, capitals from 4, small letters from 6, the base
// line at 13 and tails down to 15.
std::vector<std::pair<char, Shape>> Letters() {
    return {
        {'E', Either(Either(Bar(4, 4, 5.5, 13), Bar(4, 4, 11, 5.5)), Either(Bar(4, 7.75, 10.5, 9.25), Bar(4, 11.5, 11, 13)))},
        {'H', Either(Either(Bar(4, 4, 5.5, 13), Bar(10, 4, 11.5, 13)), Bar(4, 7.75, 11, 9.25))},
        {'g', Either(Either(Ring(4, 6, 11, 12.5), Bar(9.5, 6, 11, 14)), Bar(4.5, 13.5, 10.5, 15))},
        {'i', Either(Bar(7, 6, 8.5, 13), Bar(7, 4, 8.5, 5.5))},
        {'l', Bar(7, 4, 8.5, 13)},
        {'o', Ring(4, 6, 11, 13)},
        {'w', Bar(3, 6, 13, 13)},           // a solid block: not this letter
        {'x', Either(Slant(4.9, 10.1, 6, 13), Slant(10.1, 4.9, 6, 13))},
    };
}

std::vector<std::uint8_t> TestFont(const std::vector<std::pair<char, Shape>>& letters) {
    std::vector<std::uint8_t> font = {'Q', 'B', 'F', '1'};
    const auto u16 = [&](std::size_t v) { font.push_back(static_cast<std::uint8_t>(v & 255U)); font.push_back(static_cast<std::uint8_t>(v >> 8U)); };
    u16(letters.size()); u16(letters.size()); u16(0x20); u16(0);
    for (const std::uint8_t byte : {4, 16, 16, 2}) font.push_back(byte);
    for (std::size_t i = 0; i < letters.size(); ++i) {
        u16(static_cast<std::size_t>(letters[i].first)); u16(i);
        for (const std::uint8_t byte : {4, 9, 0, 0}) font.push_back(byte);
    }
    for (const auto& [code, shape] : letters) {
        std::uint8_t levels[256];
        for (int i = 0; i < 256; ++i) {
            int inside = 0;
            for (int s = 0; s < 256; ++s) inside += shape(i % 16 + (s % 16 + 0.5) / 16, i / 16 + (s / 16 + 0.5) / 16);
            levels[i] = static_cast<std::uint8_t>((inside * 15 + 128) / 256);
        }
        for (int i = 0; i < 256; i += 2) font.push_back(static_cast<std::uint8_t>((levels[i] << 4U) | levels[i + 1]));
    }
    return font;
}

} // namespace

int main() {
    try {
        const auto letters = Letters();
        const auto font = TestFont(letters);
        const std::size_t directory = 16 + letters.size() * 8;
        const auto cellOf = [&](char code) {
            std::size_t i = 0;
            while (letters[i].first != code) ++i;
            return directory + i * 2048;
        };
        std::string error;
        std::uint32_t drawn = 0;
        const auto traced = UpscaleQbfFont(font, 64, &error);
        const auto out = DrawQbfFont(font, 64, &error, &drawn);
        Check(!out.empty() && out.size() == traced.size(), "generation failed: " + error);
        for (std::size_t i = 0; i < directory; ++i) Check(out[i] == traced[i], "header, characters and metrics copied unchanged");
        Check(drawn == letters.size() - 1, "every letter but the block is drawn from strokes, not " + std::to_string(drawn));
        Check(std::equal(out.begin() + cellOf('w'), out.begin() + cellOf('w') + 2048, traced.begin() + cellOf('w')), "a glyph the strokes do not fit is traced");

        const auto level = [&](char code, int x, int y) {
            const auto byte = out[cellOf(code) + (static_cast<std::size_t>(y) * 64 + x) / 2];
            return x % 2 ? byte & 15 : byte >> 4;
        };
        // The dot of the i stands clear of its stem, the stem reaches the base line and ends there.
        Check(level('i', 30, 17) == 15 && level('i', 30, 21) == 0 && level('i', 30, 26) == 15, "a clear gap under the dot");
        Check(level('i', 30, 51) == 15 && level('i', 30, 52) == 0, "the stem ends on the base line");
        // Capitals share their top line and have square corners.
        for (const char code : {'E', 'H', 'l'}) Check(level(code, code == 'l' ? 30 : 18, 16) == 15 && level(code, code == 'l' ? 30 : 18, 15) == 0, "capitals start on their line");
        Check(level('E', 16, 16) == 15 && level('E', 16, 51) == 15, "square corners");
        Check(level('o', 30, 38) == 0 && level('o', 30, 26) == 15 && level('o', 17, 38) == 15, "the o is an open ring");

        Check(DrawQbfFont(font, 64, &error) == out, "the same input gives the same output");
        auto few = letters;
        few.erase(few.begin());
        const auto without = TestFont(few);
        Check(DrawQbfFont(without, 64, &error, &drawn) == UpscaleQbfFont(without, 64, &error) && drawn == 0, "a font without the measured letters is traced");
        auto bad = font;
        bad[13] = 255;
        Check(DrawQbfFont(bad, 64, &error).empty() && !error.empty(), "reject malformed header");
        std::puts("oot3d_native_font_strokes_tests: ok");
        return 0;
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "oot3d_native_font_strokes_tests: %s\n", exception.what());
        return 1;
    }
}
