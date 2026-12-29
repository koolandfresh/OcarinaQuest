#include "oot3d_native_font_strokes.h"

#include "oot3d_native_font_upscale.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <thread>

// Lengths are in source pixels, y grows downwards.
//
// A glyph is a list of strokes separated by semicolons. A stroke starts with M x y and goes on with
//   L x y               a straight line
//   H x y               a quarter of an ellipse that leaves horizontally and arrives vertically
//   V x y               a quarter of an ellipse that leaves vertically and arrives horizontally
//   C x y x y x y       a cubic curve
// and is drawn with a pen as wide as the font's stems and as high as its bars. D x y is a square
// dot, and P x y x y ... a filled shape.
//
// x runs from 0 (the pen touches the glyph's left edge) to 1 (its right edge). y runs from 0 (the
// pen touches the glyph's top line) to 1 (the base line); -1 is the top of a tall small letter, whose
// own line is that of x, and 2 the bottom of a tail. Y -5 and 5 are the top and base line
// themselves, for slanted strokes. The points of P are fractions of the glyph's box.
//
// A stroke that ends on a line or at an edge is cut along it, any other end square to the stroke.

namespace Oot3dNativeGame {
namespace {

struct StrokeGlyph {
    char16_t code;
    double pen;             // weight against the font's own strokes
    const char* strokes;
};

constexpr StrokeGlyph kGlyphs[] = {
    {0x0041, 1.0, "M.02 5 L.5 -5;M.98 5 L.5 -5;M.2 .68 L.8 .68"},  // A
    {0x0042, 1.0, "M0 0 L0 1;M0 0 L.56 0 H.93 .235 V.56 .47 L0 .47;M0 .47 L.6 .47 H1 .735 V.6 1 L0 1"},  // B
    {0x0043, 1.0, "M.96 .28 C.88 .1 .73 0 .53 0 H0 .5 V.53 1 C.75 1 .9 .89 .97 .7"},  // C
    {0x0044, 1.0, "M0 0 L0 1;M0 0 L.42 0 H1 .5 V.42 1 L0 1"},  // D
    {0x0045, 1.0, "M0 0 L0 1;M0 0 L1 0;M0 .48 L.93 .48;M0 1 L1 1"},  // E
    {0x0046, 1.0, "M0 0 L0 1;M0 0 L1 0;M0 .5 L.9 .5"},  // F
    {0x0047, 1.0, "M.95 .28 C.87 .1 .73 0 .53 0 H0 .5 V.53 1 C.74 1 .9 .95 1 .82 L1 .54;M.58 .54 L1 .54"},  // G
    {0x0048, 1.0, "M0 0 L0 1;M1 0 L1 1;M0 .48 L1 .48"},  // H
    {0x0049, 1.0, "M.5 0 L.5 1"},  // I
    {0x004A, 1.0, "M1 0 L1 .68 V.5 1 H0 .68"},  // J
    {0x004B, 1.0, "M0 0 L0 1;M.95 0 L0 .67;M.36 .4 L1 1"},  // K
    {0x004C, 1.0, "M0 0 L0 1;M0 1 L1 1"},  // L
    {0x004D, 1.0, "M0 0 L0 1;M1 0 L1 1;M.04 -5 L.5 5;M.96 -5 L.5 5"},  // M
    {0x004E, 1.0, "M0 0 L0 1;M1 0 L1 1;M.04 -5 L.96 5"},  // N
    {0x004F, 1.0, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},  // O
    {0x0050, 1.0, "M0 0 L0 1;M0 0 L.55 0 H1 .27 V.55 .54 L0 .54"},  // P
    {0x0051, 1.0, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0;M.62 .72 L.96 2"},  // Q
    {0x0052, 1.0, "M0 0 L0 1;M0 0 L.55 0 H.92 .26 V.55 .52 L0 .52;M.5 .52 L.55 .52 H.9 .74 L.97 5"},  // R
    {0x0053, 1.0, "M.93 .29 C.89 .09 .7 0 .49 0 H.03 .25 C.03 .43 .25 .46 .5 .5 C.77 .545 1 .57 1 .745 V.5 1 C.24 1 .05 .9 0 .68"},  // S
    {0x0054, 1.0, "M0 0 L1 0;M.5 0 L.5 1"},  // T
    {0x0055, 1.0, "M0 0 L0 .62 V.5 1 H1 .62 L1 0"},  // U
    {0x0056, 1.0, "M.02 -5 L.5 5;M.98 -5 L.5 5"},  // V
    {0x0057, 1.0, "M.02 -5 L.26 5;M.5 -5 L.26 5;M.5 -5 L.74 5;M.98 -5 L.74 5"},  // W
    {0x0058, 1.0, "M.04 -5 L.98 5;M.96 -5 L.02 5"},  // X
    {0x0059, 1.0, "M.02 -5 L.5 .58;M.98 -5 L.5 .58;M.5 .5 L.5 1"},  // Y
    {0x005A, 1.0, "M.03 0 L1 0;M.93 -5 L.07 5;M0 1 L1 1"},  // Z
    {0x0061, 1.0, "M.07 .27 C.12 .08 .3 0 .52 0 H1 .33 L1 1;M1 .43 L.42 .43 H0 .72 V.4 1 C.68 1 1 .9 1 .62"},  // a
    {0x0062, 1.0, "M0 -1 L0 1;M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},  // b
    {0x0063, 1.0, "M.96 .31 C.88 .1 .72 0 .53 0 H0 .5 V.53 1 C.74 1 .9 .89 .97 .68"},  // c
    {0x0064, 1.0, "M1 -1 L1 1;M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},  // d
    {0x0065, 1.0, "M.02 .49 L.98 .49;M1 .6 L1 .5 V.5 0 H0 .5 V.52 1 C.72 1 .88 .93 .96 .75"},  // e
    {0x0066, 1.0, "M.4 1 L.4 -.45 V1 -1;M0 0 L.95 0"},  // f
    {0x0067, 1.0, "M.5 0 H1 .46 V.5 .92 H0 .46 V.5 0;M1 0 L1 1.2 V.5 2 C.26 2 .1 1.9 .02 1.55"},  // g
    {0x0068, 1.0, "M0 -1 L0 1;M0 .47 V.52 0 H1 .42 L1 1"},  // h
    {0x0069, 1.0, "M.5 0 L.5 1;D.5 -1"},  // i
    {0x006A, 1.0, "M1 0 L1 1.1 V0 2;D1 -1"},  // j
    {0x006B, 1.0, "M0 -1 L0 1;M.95 0 L0 .7;M.36 .42 L1 1"},  // k
    {0x006C, 1.0, "M.5 -1 L.5 1"},  // l
    {0x006D, 1.0, "M0 0 L0 1;M0 .42 V.27 0 H.5 .36 L.5 1;M.5 .42 V.77 0 H1 .36 L1 1"},  // m
    {0x006E, 1.0, "M0 0 L0 1;M0 .47 V.52 0 H1 .42 L1 1"},  // n
    {0x006F, 1.0, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},  // o
    {0x0070, 1.0, "M0 0 L0 2;M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},  // p
    {0x0071, 1.0, "M1 0 L1 2;M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},  // q
    {0x0072, 1.0, "M0 0 L0 1;M0 .5 V1 0"},  // r
    {0x0073, 1.0, "M.92 .27 C.86 .08 .7 0 .49 0 H.04 .25 C.04 .43 .25 .46 .5 .5 C.77 .545 1 .57 1 .745 V.5 1 C.24 1 .07 .91 0 .71"},  // s
    {0x0074, 1.0, "M.38 -1 L.38 .66 V1 1;M0 0 L.96 0"},  // t
    {0x0075, 1.0, "M1 0 L1 1;M0 0 L0 .58 V.48 1 H1 .53"},  // u
    {0x0076, 1.0, "M.02 -5 L.5 5;M.98 -5 L.5 5"},  // v
    {0x0077, 1.0, "M.02 -5 L.26 5;M.5 -5 L.26 5;M.5 -5 L.74 5;M.98 -5 L.74 5"},  // w
    {0x0078, 1.0, "M.05 -5 L.97 5;M.95 -5 L.03 5"},  // x
    {0x0079, 1.0, "M.02 -5 L.52 5;M.98 -5 L.52 1.2 C.42 1.75 .28 2 .04 2"},  // y
    {0x007A, 1.0, "M.03 0 L1 0;M.91 -5 L.09 5;M0 1 L1 1"},  // z
    {0x0030, 1.0, "M.5 0 H1 .4 L1 .6 V.5 1 H0 .6 L0 .4 V.5 0"},  // 0
    {0x0031, 1.0, "M1 0 L1 1;M1 .06 C.8 .17 .45 .23 0 .23"},  // 1
    {0x0032, 1.0, "M.03 .28 C.06 .09 .22 0 .5 0 H.98 .27 C.98 .55 .1 .64 .06 5;M0 1 L1 1"},  // 2
    {0x0033, 1.0, "M.04 .25 C.08 .08 .26 0 .5 0 H.94 .235 V.5 .47 L.34 .47;M.45 .47 L.5 .47 H1 .735 V.5 1 C.22 1 .05 .91 0 .73"},  // 3
    {0x0034, 1.0, "M.74 0 L.74 1;M.69 -5 L0 .7;M0 .7 L1 .7"},  // 4
    {0x0035, 1.0, "M.93 0 L.16 0;M.17 0 L.09 .52;M.09 .53 C.18 .41 .32 .36 .5 .36 H1 .68 V.48 1 C.24 1 .05 .92 0 .74"},  // 5
    {0x0036, 1.0, "M.94 .24 C.88 .08 .72 0 .53 0 H0 .5 L0 .69;M.5 .38 H1 .69 V.5 1 H0 .69 V.5 .38"},  // 6
    {0x0037, 1.0, "M0 0 L1 0;M.95 -5 C.62 .3 .36 .62 .32 1"},  // 7
    {0x0038, 1.0, "M.5 0 H.94 .235 V.5 .47 H.06 .235 V.5 0;M.5 .47 H1 .735 V.5 1 H0 .735 V.5 .47"},  // 8
    {0x0039, 1.0, "M.06 .76 C.12 .92 .28 1 .47 1 H1 .5 L1 .31;M.5 .62 H0 .31 V.5 0 H1 .31 V.5 .62"},  // 9
    {0x002E, 1.0, "D.5 1"},  // .
    {0x003A, 1.0, "D.5 0;D.5 1"},  // :
    {0x002D, 1.0, "M0 .5 L1 .5"},  // -
    {0x005F, 1.0, "M0 .5 L1 .5"},  // _
    {0x2014, 1.0, "M0 .5 L1 .5"},
    {0x002F, 1.0, "M1 0 L0 1"},  // /
    {0x005C, 1.0, "M0 0 L1 1"},  // backslash
    {0x002B, 1.0, "M0 .5 L1 .5;M.5 0 L.5 1"},  // +
    {0x003D, 1.0, "M0 0 L1 0;M0 1 L1 1"},  // =
    {0x0028, 1.0, "M1 0 C-.33 .3 -.33 .7 1 1"},  // (
    {0x0029, 1.0, "M0 0 C1.33 .3 1.33 .7 0 1"},  // )
    {0x005B, 1.0, "M0 0 L0 1;M0 0 L1 0;M0 1 L1 1"},  // [
    {0x005D, 1.0, "M1 0 L1 1;M0 0 L1 0;M0 1 L1 1"},  // ]
    {0x002C, 1.0, "P.12 0 1 0 1 .58 .52 1 0 1 .34 .62 .12 .62"},  // ,
    {0x003B, 1.0, "D.6 0;P.12 .64 1 .64 1 .84 .52 1 0 1 .34 .86 .12 .86"},  // ;
    {0x0021, 1.0, "P0 0 1 0 .84 .73 .16 .73;D.5 1"},  // !
    {0x00A1, 1.0, "P0 1 1 1 .84 .27 .16 .27;D.5 0"},
    {0x003F, 1.0, "M0 .29 C.03 .09 .2 0 .5 0 H1 .25 C1 .46 .5 .46 .5 .74;D.5 1"},  // ?
    {0x00BF, 1.0, "M1 .71 C.97 .91 .8 1 .5 1 H0 .75 C0 .54 .5 .54 .5 .26;D.5 0"},
    {0x0027, 1.0, "P0 0 1 0 .82 1 .18 1"},  // '
    {0x0022, 1.0, "P0 0 .44 0 .36 1 .08 1;P.56 0 1 0 .92 1 .64 1"},  // "
    {0x201C, 1.0, "P.12 0 .46 0 .3 1 0 1;P.66 0 1 0 .84 1 .54 1"},
    {0x201E, 1.0, "P.12 0 .46 0 .3 1 0 1;P.66 0 1 0 .84 1 .54 1"},
    {0x00DF, 1.0, "M0 1 L0 .3 V.45 0 H.88 .24 V.5 .46 L.4 .46;M.5 .46 H1 .73 V.5 1 L.34 1"},
    {0x00D8, 1.0, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0;M.95 -.03 L.05 1.03"},
    {0x00F8, 1.0, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0;M.95 -.03 L.05 1.03"},
    {0x0152, 1.0, "M.52 0 L.4 0 H0 .5 V.4 1 L.52 1;M.55 0 L.55 1;M.5 0 L1 0;M.55 .48 L.95 .48;M.5 1 L1 1"},
    {0x00C6, 1.0, "M0 1 L.46 0;M.56 0 L.56 1;M.44 0 L1 0;M.56 .48 L.95 .48;M.56 1 L1 1;M.15 .69 L.56 .69"},
    {0x0153, 1.0, "M.27 0 H.53 .5 V.27 1 H0 .5 V.27 0;M.53 .49 L1 .49;M1 .6 L1 .5 V.76 0 H.53 .5 V.77 1 C.87 1 .94 .93 .98 .76"},
    {0x00E6, 1.0, "M.03 .26 C.06 .08 .15 0 .26 0 H.52 .33 L.52 .6;M.52 .43 L.22 .43 H0 .72 V.21 1 C.35 1 .52 .9 .52 .62;M.52 .49 L1 .49;M1 .6 L1 .5 V.76 0 H.52 .5 V.77 1 C.87 1 .94 .93 .98 .76"},
    {0x0025, 0.75, "M.21 0 H.42 .23 V.21 .46 H0 .23 V.21 0;M.79 .54 H1 .77 V.79 1 H.58 .77 V.79 .54;M.8 -5 L.2 5"},  // %
    {0x0026, 1.0, "M.97 5 L.27 .34 C.12 .12 .26 0 .44 0 C.72 0 .76 .22 .58 .34 C.42 .45 0 .5 0 .75 V.38 1 C.66 1 .86 .82 .92 .52"},  // &
    {0x00AB, 0.85, "M.45 0 L0 .5 L.45 1;M1 0 L.55 .5 L1 1"},
    {0x00BB, 0.85, "M0 0 L.45 .5 L0 1;M.55 0 L1 .5 L.55 1"},
    {0x003C, 1.0, "M1 0 L0 .5 L1 1"},  // <
    {0x003E, 1.0, "M0 0 L1 .5 L0 1"},  // >
    {0x0023, 0.85, "M.4 -5 L.2 5;M.82 -5 L.62 5;M.06 .32 L1 .32;M0 .68 L.94 .68"},  // #
    {0x00B0, 0.7, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},
    {0x00BA, 0.7, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},
    {0x20AC, 0.9, "M.97 .24 C.88 .08 .78 0 .64 0 H.18 .5 V.64 1 C.78 1 .9 .92 .98 .76;M0 .4 L.78 .4;M0 .62 L.72 .62"},
    {0x00B7, 1.0, "D.5 .5"},
};

// Letters with a mark above or below: the letter (0x0131: i without its dot) and the mark.
enum class Mark : std::uint8_t { Grave, Acute, Circumflex, Tilde, Dieresis, Ring, Cedilla };
struct MarkedGlyph {
    char16_t code;
    char16_t letter;
    Mark mark;
};
constexpr MarkedGlyph kMarked[] = {
    {0x00C0, 'A', Mark::Grave}, {0x00C1, 'A', Mark::Acute}, {0x00C2, 'A', Mark::Circumflex}, {0x00C3, 'A', Mark::Tilde},
    {0x00C4, 'A', Mark::Dieresis}, {0x00C5, 'A', Mark::Ring}, {0x00C7, 'C', Mark::Cedilla},
    {0x00C8, 'E', Mark::Grave}, {0x00C9, 'E', Mark::Acute}, {0x00CA, 'E', Mark::Circumflex}, {0x00CB, 'E', Mark::Dieresis},
    {0x00CC, 'I', Mark::Grave}, {0x00CD, 'I', Mark::Acute}, {0x00CE, 'I', Mark::Circumflex}, {0x00CF, 'I', Mark::Dieresis},
    {0x00D1, 'N', Mark::Tilde},
    {0x00D2, 'O', Mark::Grave}, {0x00D3, 'O', Mark::Acute}, {0x00D4, 'O', Mark::Circumflex}, {0x00D5, 'O', Mark::Tilde}, {0x00D6, 'O', Mark::Dieresis},
    {0x00D9, 'U', Mark::Grave}, {0x00DA, 'U', Mark::Acute}, {0x00DB, 'U', Mark::Circumflex}, {0x00DC, 'U', Mark::Dieresis},
    {0x00DD, 'Y', Mark::Acute}, {0x0178, 'Y', Mark::Dieresis},
    {0x00E0, 'a', Mark::Grave}, {0x00E1, 'a', Mark::Acute}, {0x00E2, 'a', Mark::Circumflex}, {0x00E3, 'a', Mark::Tilde},
    {0x00E4, 'a', Mark::Dieresis}, {0x00E5, 'a', Mark::Ring}, {0x00E7, 'c', Mark::Cedilla},
    {0x00E8, 'e', Mark::Grave}, {0x00E9, 'e', Mark::Acute}, {0x00EA, 'e', Mark::Circumflex}, {0x00EB, 'e', Mark::Dieresis},
    {0x00EC, 0x0131, Mark::Grave}, {0x00ED, 0x0131, Mark::Acute}, {0x00EE, 0x0131, Mark::Circumflex}, {0x00EF, 0x0131, Mark::Dieresis},
    {0x00F1, 'n', Mark::Tilde},
    {0x00F2, 'o', Mark::Grave}, {0x00F3, 'o', Mark::Acute}, {0x00F4, 'o', Mark::Circumflex}, {0x00F5, 'o', Mark::Tilde}, {0x00F6, 'o', Mark::Dieresis},
    {0x00F9, 'u', Mark::Grave}, {0x00FA, 'u', Mark::Acute}, {0x00FB, 'u', Mark::Circumflex}, {0x00FC, 'u', Mark::Dieresis},
    {0x00FD, 'y', Mark::Acute}, {0x00FF, 'y', Mark::Dieresis},
};
constexpr const char* kDotlessI = "M.5 0 L.5 1";

// The marks: width and height, pen, strokes.
struct MarkShape {
    double width, height, pen;
    const char* strokes;
};
constexpr MarkShape kMarkShapes[] = {
    {2.7, 1.9, 1.0, "P0 0 .62 0 1 1 .56 1"},
    {2.7, 1.9, 1.0, "P.38 0 1 0 .44 1 0 1"},
    {4.0, 1.9, 1.0, "P.34 0 .66 0 1 1 .68 1 .5 .46 .32 1 0 1"},
    {4.3, 1.7, 0.72, "M0 .95 C.05 .2 .2 0 .34 .1 C.5 .22 .52 .82 .68 .9 C.84 .97 .96 .7 1 .05"},
    {3.7, 1.5, 1.0, "P0 0 .4 0 .4 1 0 1;P.6 0 1 0 1 1 .6 1"},
    {3.1, 2.6, 0.6, "M.5 0 H1 .5 V.5 1 H0 .5 V.5 0"},
    {3.0, 2.5, 0.72, "M.55 -.4 L.55 .3 C1.1 .3 1.1 1 .5 1 L0 1"},
};
constexpr double kMarkGap = 0.65;           // clear space between a letter and a mark above it

constexpr int kSource = 16;
constexpr double kBarHeight = 1.5;          // height of the pen for a stem of kStemWidth
constexpr double kStemWidth = 1.6;
constexpr double kLineStep = 0.25;          // the font's lines are placed on multiples of this, so that they stay sharp
constexpr double kInk = 0.05;               // coverage that counts as ink when a glyph is measured
constexpr double kCircle = 0.5523;          // control point distance of a quarter circle
constexpr int kCurvePoints = 16;
constexpr int kFitSamples = 8, kDrawSamples = 4;   // samples per pixel and direction
constexpr double kFitStep = 0.32, kFitStop = 0.03;
constexpr double kFitLimit = 0.34;          // squared error against ink above which the strokes do not fit a glyph
constexpr double kNoLine = -1000.0;

using Cell = std::array<double, kSource * kSource>;

struct Point {
    double x = 0.0, y = 0.0;
};

struct Command {
    char kind = 0;
    std::vector<double> values;
};
using Stroke = std::vector<Command>;

std::vector<Stroke> Parse(const char* text) {
    std::vector<Stroke> strokes(1);
    while (*text) {
        if (*text == ';') {
            strokes.emplace_back();
            ++text;
        } else if (*text >= 'A' && *text <= 'Z') {
            strokes.back().push_back({*text++, {}});
        } else if (*text == ' ') {
            ++text;
        } else {
            char* end = nullptr;
            strokes.back().back().values.push_back(std::strtod(text, &end));
            text = end;
        }
    }
    return strokes;
}

// Where a glyph's strokes go.
struct Frame {
    double left = 0.0, right = 0.0;         // edges of the ink
    double top = 0.0, bottom = 0.0;         // lines -5 and 5, and the box of the filled shapes
    std::vector<std::pair<double, double>> lines;   // y of the description and where it lies, ascending
    double penWidth = 0.0, penHeight = 0.0;
    bool clip = false;                      // slanted strokes that would stand out past the edges are cut there

    double X(double x) const { return left + penWidth / 2 + x * (right - left - penWidth); }
    double Y(double y) const {
        if (y == -5.0) return top;
        if (y == 5.0) return bottom;
        std::size_t i = 0;
        while (i + 2 < lines.size() && y > lines[i + 1].first) ++i;
        const auto [y0, at0] = lines[i];
        const auto [y1, at1] = lines[i + 1];
        return at0 + (y - y0) * (at1 - at0) / (y1 - y0);
    }
    double Line(double y) const {
        for (const auto& [value, at] : lines)
            if (value == y) return at;
        return kNoLine;
    }
};

// A square raster of samples over the 16 x 16 cell.
struct Raster {
    int size;
    std::vector<std::uint8_t> ink;
    explicit Raster(int n) : size(n), ink(static_cast<std::size_t>(n) * n) {}
    double At(int i) const { return (i + 0.5) * kSource / size; }
    int Index(double at) const { return std::clamp(static_cast<int>(std::floor(at * size / kSource)), 0, size - 1); }
};

template <typename Inside> void Fill(Raster& raster, const Frame& frame, Point low, Point high, Inside inside) {
    if (frame.clip) {
        low.x = std::max(low.x, frame.left);
        high.x = std::min(high.x, frame.right);
    }
    if (high.x < low.x || high.y < low.y) return;
    for (int j = raster.Index(low.y); j <= raster.Index(high.y); ++j)
        for (int i = raster.Index(low.x); i <= raster.Index(high.x); ++i) {
            const double x = raster.At(i), y = raster.At(j);
            if (x < low.x || x > high.x || y < low.y || y > high.y) continue;
            auto& sample = raster.ink[static_cast<std::size_t>(j) * raster.size + i];
            if (!sample && inside(x, y)) sample = 1;
        }
}

struct Cut {
    bool start = false;
    Point at, normal;
    double reach = 0.0;                     // length of the stroke's end the cut applies to
};

void DrawStroke(Raster& raster, const Frame& frame, const Stroke& stroke) {
    std::vector<Point> path;
    Point first, last;                      // the ends as the description gives them
    for (const auto& [kind, v] : stroke) {
        if (kind == 'D') {
            // The dot of a small letter stands a little higher than a tall letter, clear of its stem.
            const double width = frame.penWidth + 0.06, height = frame.penHeight + (v[1] < 0.0 ? 0.05 : 0.12);
            const double x = frame.X(v[0]), y = frame.Y(v[1]) - (v[1] < 0.0 ? 0.3 : v[1] >= 1.0 ? 0.06 : 0.0);
            Fill(raster, frame, {x - width / 2, y - height / 2}, {x + width / 2, y + height / 2}, [](double, double) { return true; });
            return;
        }
        if (kind == 'P') {
            std::vector<Point> shape;
            for (std::size_t i = 0; i + 1 < v.size(); i += 2)
                shape.push_back({frame.left + v[i] * (frame.right - frame.left), frame.top + v[i + 1] * (frame.bottom - frame.top)});
            Fill(raster, frame, {frame.left - 1, frame.top - 1}, {frame.right + 1, frame.bottom + 1}, [&](double x, double y) {
                bool inside = false;
                for (std::size_t i = 0; i < shape.size(); ++i) {
                    const Point a = shape[i], b = shape[(i + 1) % shape.size()];
                    if ((a.y <= y) != (b.y <= y) && x < a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y)) inside = !inside;
                }
                return inside;
            });
            return;
        }
        last = {v[v.size() - 2], v[v.size() - 1]};
        const Point end{frame.X(last.x), frame.Y(last.y)};
        if (kind == 'M') {
            first = last;
            path.push_back(end);
            continue;
        }
        if (kind == 'L') {
            path.push_back(end);
            continue;
        }
        const Point from = path.back();
        Point c1, c2;
        if (kind == 'H') {
            c1 = {from.x + (end.x - from.x) * kCircle, from.y};
            c2 = {end.x, end.y - (end.y - from.y) * kCircle};
        } else if (kind == 'V') {
            c1 = {from.x, from.y + (end.y - from.y) * kCircle};
            c2 = {end.x - (end.x - from.x) * kCircle, end.y};
        } else {
            c1 = {frame.X(v[0]), frame.Y(v[1])};
            c2 = {frame.X(v[2]), frame.Y(v[3])};
        }
        for (int i = 1; i <= kCurvePoints; ++i) {
            const double t = static_cast<double>(i) / kCurvePoints, s = 1.0 - t;
            const double a = s * s * s, b = 3 * s * s * t, c = 3 * s * t * t, d = t * t * t;
            path.push_back({a * from.x + b * c1.x + c * c2.x + d * end.x, a * from.y + b * c1.y + c * c2.y + d * end.y});
        }
    }
    if (path.size() < 2) return;

    std::vector<Cut> cuts;
    if (std::hypot(path.front().x - path.back().x, path.front().y - path.back().y) > 1e-6)
        for (const bool start : {true, false}) {
            const Point given = start ? first : last;
            const Point tip = start ? path.front() : path.back(), before = start ? path[1] : path[path.size() - 2];
            const double length = std::hypot(tip.x - before.x, tip.y - before.y);
            const Point way{(tip.x - before.x) / length, (tip.y - before.y) / length};
            Cut cut{start, tip, way, 1.0};
            double longer = 0.0;
            const double down = way.y < 0 ? -1.0 : 1.0, across = way.x < 0 ? -1.0 : 1.0;
            const double line = frame.Line(given.y);
            if (given.y == -5.0 || given.y == 5.0) {
                cut.normal = {0.0, down};
                longer = 1.3;
                cut.reach = 2.2;
            } else if (line != kNoLine && std::fabs(way.y) > 0.35 * std::fabs(way.x) && std::fabs(way.y) > 0.3 &&
                       ((way.y < 0 && given.y <= 0) || (way.y > 0 && given.y >= 1))) {
                const double on = line + down * frame.penHeight / 2, step = std::fabs(on - tip.y) / std::fabs(way.y);
                cut.at = {tip.x + way.x * step, tip.y + way.y * step};
                cut.normal = {0.0, down};
                longer = 1.3;
                cut.reach = 2.2;
            } else if ((given.x == 0.0 || given.x == 1.0) && std::fabs(way.x) > 0.9 && (way.x < 0) == (given.x == 0.0)) {
                cut.at = {tip.x + across * frame.penWidth / 2, tip.y};
                cut.normal = {across, 0.0};
                longer = 1.0;
                cut.reach = 1.5;
            }
            if (longer > 0.0) {
                const Point far{cut.at.x + way.x * longer, cut.at.y + way.y * longer};
                if (start) path.insert(path.begin(), far);
                else path.push_back(far);
                cut.reach += longer;
            }
            cuts.push_back(cut);
        }

    std::vector<double> along{0.0};
    for (std::size_t i = 1; i < path.size(); ++i) along.push_back(along.back() + std::hypot(path[i].x - path[i - 1].x, path[i].y - path[i - 1].y));
    const double w = frame.penWidth, h = frame.penHeight;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        const Point a = path[i], b = path[i + 1];
        const double dx = (b.x - a.x) / w, dy = (b.y - a.y) / h, length = dx * dx + dy * dy;
        if (length < 1e-12) continue;
        Fill(raster, frame, {std::min(a.x, b.x) - w / 2, std::min(a.y, b.y) - h / 2}, {std::max(a.x, b.x) + w / 2, std::max(a.y, b.y) + h / 2}, [&](double x, double y) {
            const double px = (x - a.x) / w, py = (y - a.y) / h;
            const double t = std::clamp((px * dx + py * dy) / length, 0.0, 1.0);
            const double ex = px - t * dx, ey = py - t * dy;
            if (ex * ex + ey * ey >= 0.25) return false;
            for (const auto& cut : cuts)
                if ((cut.start ? along[i] : along.back() - along[i + 1]) < cut.reach && (x - cut.at.x) * cut.normal.x + (y - cut.at.y) * cut.normal.y > 0) return false;
            return true;
        });
    }
}

// Coverage 0..1 of `size` x `size` pixels.
std::vector<double> Coverage(const Raster& raster, int size) {
    const int samples = raster.size / size;
    std::vector<double> out(static_cast<std::size_t>(size) * size);
    for (int j = 0; j < raster.size; ++j)
        for (int i = 0; i < raster.size; ++i) out[static_cast<std::size_t>(j / samples) * size + i / samples] += raster.ink[static_cast<std::size_t>(j) * raster.size + i];
    for (auto& value : out) value /= samples * samples;
    return out;
}

struct Box {
    double left = 0.0, right = 0.0, top = 0.0, bottom = 0.0;
};
// The edges of a glyph's ink, to a fraction of a pixel, over the rows from `from` up to `to`.
std::optional<Box> Measure(const Cell& cell, int from = 0, int to = kSource) {
    std::array<double, kSource> column{}, row{};
    for (int y = from; y < to; ++y)
        for (int x = 0; x < kSource; ++x) {
            column[x] = std::max(column[x], cell[y * kSource + x]);
            row[y] = std::max(row[y], cell[y * kSource + x]);
        }
    const auto edges = [](const std::array<double, kSource>& line, double* low, double* high) {
        int a = 0, b = kSource - 1;
        while (a < kSource && line[a] <= kInk) ++a;
        if (a == kSource) return false;
        while (line[b] <= kInk) --b;
        *low = a + 1 - line[a];
        *high = b + line[b];
        return true;
    };
    Box box;
    if (!edges(column, &box.left, &box.right) || !edges(row, &box.top, &box.bottom)) return std::nullopt;
    return box;
}

struct Lines {
    double capital = 0.0, small = 0.0, base = 0.0, tail = 0.0;
    double width = 0.0, height = 0.0;       // of the pen
};

bool OneOf(char16_t code, std::u16string_view set) { return set.find(code) != std::u16string_view::npos; }
bool Letter(char16_t c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == 0x0131 || (c >= 0x00C0 && c != 0x00D7 && c != 0x00F7 && c < 0x0180);
}
bool Small(char16_t c) { return (c >= 'a' && c <= 'z') || c == 0x0131 || (c >= 0x00E0 && c <= 0x00FF) || c == 0x0153; }

Frame FrameOf(char16_t code, const Box& box, const Lines& lines, double pen) {
    Frame frame;
    frame.penWidth = lines.width * pen;
    frame.penHeight = lines.height * pen;
    frame.left = box.left;
    frame.right = box.right;
    frame.clip = OneOf(code, u"MNZz7");
    const double half = frame.penHeight / 2;
    if (Letter(code)) {
        const bool tall = OneOf(code, u"bdfhijklt");
        const double top = Small(code) ? lines.small : lines.capital;
        if (tall) frame.lines.push_back({-1.0, lines.capital + half});
        frame.lines.push_back({0.0, top + half});
        frame.lines.push_back({1.0, lines.base - half});
        if (OneOf(code, u"gpqyj")) frame.lines.push_back({2.0, lines.tail - half});
        if (code == 'Q') frame.lines.push_back({2.0, box.bottom + 0.1 - half});
        frame.top = tall ? lines.capital : top;
        frame.bottom = lines.base;
        return frame;
    }
    frame.top = OneOf(code, u"!?") ? lines.capital : code == ':' ? lines.small : box.top;
    frame.bottom = OneOf(code, u".:!?") ? lines.base : box.bottom;
    double y0 = frame.top + half, y1 = frame.bottom - half;
    if (code == '.') y0 = y1 - 1.0;
    if (y1 - y0 < 0.2) {
        y0 = (frame.top + frame.bottom) / 2 - 0.001;
        y1 = y0 + 0.002;
    }
    frame.lines = {{0.0, y0}, {1.0, y1}};
    return frame;
}

std::vector<double> Draw(const Frame& frame, const std::vector<Stroke>& strokes, int size, int samples) {
    Raster raster(size * samples);
    for (const auto& stroke : strokes) DrawStroke(raster, frame, stroke);
    return Coverage(raster, size);
}

// Moves the left and right edge until the strokes come closest to the glyph in the rows from `from`.
double Fit(Frame& frame, const std::vector<Stroke>& strokes, const Cell& cell, int from = 0, int to = kSource) {
    const auto error = [&](double left, double right) {
        Frame moved = frame;
        moved.left = left;
        moved.right = right;
        const auto drawn = Draw(moved, strokes, kSource, kFitSamples);
        double sum = 0.0;
        for (int i = from * kSource; i < to * kSource; ++i) sum += (drawn[i] - cell[i]) * (drawn[i] - cell[i]);
        return sum;
    };
    double best = error(frame.left, frame.right);
    for (double step = kFitStep; step > kFitStop;) {
        bool moved = false;
        for (const auto& [l, r] : {std::pair{step, 0.0}, {-step, 0.0}, {0.0, step}, {0.0, -step}, {step, step}, {-step, -step}}) {
            if (frame.right + r - frame.left - l < frame.penWidth) continue;
            const double now = error(frame.left + l, frame.right + r);
            if (now >= best - 1e-4) continue;
            best = now;
            frame.left += l;
            frame.right += r;
            moved = true;
            break;
        }
        if (!moved) step /= 2;
    }
    double ink = 0.0;
    for (int i = from * kSource; i < to * kSource; ++i) ink += cell[i];
    return ink > 0.0 ? best / ink : 1.0;
}

const StrokeGlyph* Find(char16_t code) {
    for (const auto& glyph : kGlyphs)
        if (glyph.code == code) return &glyph;
    return nullptr;
}

// The drawn glyph at `size` x `size`, empty when there is no description or it does not fit.
std::vector<double> DrawGlyph(char16_t code, const Cell& cell, const Lines& lines, int size) {
    const MarkedGlyph* marked = nullptr;
    for (const auto& entry : kMarked)
        if (entry.code == code) marked = &entry;
    const char16_t letter = marked ? marked->letter : code;
    const StrokeGlyph* glyph = Find(letter);
    if (!glyph && letter != 0x0131) return {};
    const auto strokes = Parse(glyph ? glyph->strokes : kDotlessI);
    const double pen = glyph ? glyph->pen : 1.0;
    if (!marked) {
        const auto box = Measure(cell);
        if (!box) return {};
        Frame frame = FrameOf(code, *box, lines, pen);
        if (Fit(frame, strokes, cell) > kFitLimit) return {};
        return Draw(frame, strokes, size, kDrawSamples);
    }

    // The letter is fitted on the rows the mark leaves alone, the mark is centred on its own ink.
    const bool below = marked->mark == Mark::Cedilla;
    const double top = Small(letter) ? lines.small : lines.capital;
    const int split = below ? static_cast<int>(std::lround(lines.base)) : static_cast<int>(std::floor(top)) + 1;
    const int from = below ? 0 : split, to = below ? split : kSource;
    const auto box = Measure(cell, from, to);
    if (!box) return {};
    Frame frame = FrameOf(letter, *box, lines, pen);
    if (Fit(frame, strokes, cell, from, to) > kFitLimit) return {};
    const auto mark = below ? Measure(cell, split, kSource) : Measure(cell, 0, split - 1);
    if (!mark) return {};
    const auto& shape = kMarkShapes[static_cast<std::size_t>(marked->mark)];
    Frame place;
    place.penWidth = lines.width * shape.pen;
    place.penHeight = lines.height * shape.pen;
    const double middle = (mark->left + mark->right) / 2;
    place.left = middle - shape.width / 2;
    place.right = middle + shape.width / 2;
    place.bottom = below ? lines.base + shape.height : top - kMarkGap;
    place.top = place.bottom - shape.height;
    place.lines = {{0.0, place.top + place.penHeight / 2}, {1.0, place.bottom - place.penHeight / 2}};
    Raster raster(size * kDrawSamples);
    for (const auto& stroke : strokes) DrawStroke(raster, frame, stroke);
    for (const auto& stroke : Parse(shape.strokes)) DrawStroke(raster, place, stroke);
    return Coverage(raster, size);
}

std::uint32_t Read16(std::span<const std::uint8_t> bytes, std::size_t at) { return bytes[at] | (static_cast<std::uint32_t>(bytes[at + 1]) << 8U); }

} // namespace

std::vector<std::uint8_t> DrawQbfFont(std::span<const std::uint8_t> native, std::uint32_t cell, std::string* error, std::uint32_t* drawn) {
    if (drawn) *drawn = 0;
    auto font = UpscaleQbfFont(native, cell, error);
    if (font.empty()) return font;
    const std::size_t characters = Read16(native, 4), glyphs = Read16(native, 6), directory = 16 + characters * 8;
    std::map<char16_t, std::size_t> index;
    for (std::size_t i = 0; i < characters; ++i) index[static_cast<char16_t>(Read16(native, 16 + i * 8))] = Read16(native, 18 + i * 8);
    const auto read = [&](std::size_t glyph) {
        Cell out{};
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto byte = native[directory + glyph * out.size() / 2 + i / 2];
            out[i] = (i % 2 ? byte & 15U : byte >> 4U) / 15.0;
        }
        return out;
    };
    const auto box = [&](char16_t code) -> std::optional<Box> {
        const auto found = index.find(code);
        return found == index.end() || found->second >= glyphs ? std::nullopt : Measure(read(found->second));
    };

    // The font's own lines and weight, from letters that show them plainly.
    const auto e = box('E'), h = box('H'), x = box('x'), o = box('o'), g = box('g'), l = box('l');
    if (!e || !h || !x || !o || !g || !l) return font;
    const auto level = [](double y) { return std::round(y / kLineStep) * kLineStep; };
    Lines lines;
    lines.capital = level((e->top + h->top) / 2);
    lines.small = level((x->top + o->top) / 2);
    lines.base = level(h->bottom);
    lines.tail = level(g->bottom);
    lines.width = l->right - l->left;
    lines.height = lines.width * kBarHeight / kStemWidth;
    if (!(lines.capital < lines.small && lines.small + 3.0 < lines.base && lines.base < lines.tail && lines.width > 0.8 && lines.width < 3.0)) return font;

    const std::vector<std::pair<char16_t, std::size_t>> work(index.begin(), index.end());
    std::atomic<std::size_t> next{0};
    std::atomic<std::uint32_t> count{0};
    const std::size_t bytes = static_cast<std::size_t>(cell) * cell / 2;
    const auto run = [&] {
        for (std::size_t i; (i = next++) < work.size();) {
            const auto [code, glyph] = work[i];
            // A cell shared by several characters is left as it was traced.
            const auto same = std::count_if(work.begin(), work.end(), [&, at = glyph](const auto& other) { return other.second == at; });
            if (glyph >= glyphs || same > 1) continue;
            const auto pixels = DrawGlyph(code, read(glyph), lines, static_cast<int>(cell));
            if (pixels.empty()) continue;
            for (std::size_t p = 0; p < bytes; ++p) {
                const auto level4 = [&](std::size_t at) { return static_cast<std::uint8_t>(std::lround(pixels[at] * 15.0)); };
                font[directory + glyph * bytes + p] = static_cast<std::uint8_t>(level4(2 * p) << 4U | level4(2 * p + 1));
            }
            ++count;
        }
    };
    std::vector<std::thread> threads;
    const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
    for (unsigned i = 1; i < workers; ++i) threads.emplace_back(run);
    run();
    for (auto& thread : threads) thread.join();
    if (drawn) *drawn = count;
    return font;
}

} // namespace Oot3dNativeGame
