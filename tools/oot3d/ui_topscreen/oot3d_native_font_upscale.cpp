#include "oot3d_native_font_upscale.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <set>
#include <thread>
#include <utility>

// The generator works on one glyph at a time in a 20 x 20 grid of source pixels (the 16 x 16 cell
// with an empty border of two, because ink touches the cell edge in some glyphs). Lengths are in
// source pixels and angles in degrees unless a name says otherwise. Every constant is a geometric
// tolerance applied to all glyphs alike; nothing here describes the shape of any glyph.
//
// Stages per glyph:
//   1 EdgeField     each partly covered source pixel receives a straight piece of edge whose
//                   direction comes from the neighbouring coverages and whose position gives the
//                   pixel exactly its coverage (8 x 8 samples per source pixel)
//   2 SmoothField   a few steps of blur, each followed by giving every source pixel its area back
//   3 Contours      the 0.5 contour of the field as closed outlines
//   4 FillDents     a shallow dent in an outline that otherwise bends one way, such as the nick
//                   where a bowl meets a stem, is bridged
//   5 Structure     corners are found; the stretch between two corners becomes a flat stroke end,
//                   a straight line or a fitted curve; corners between lines are intersections
//   6 GlyphOutlines a drawn outline that moves a source pixel too far from its coverage has the
//                   offending stretches returned to curves, or is dropped for the start contour
// Then, for the font: the horizontal lines shared by many glyphs are found, every shape is
// levelled on them, and the outlines are filled.

namespace Oot3dNativeGame {
namespace {

constexpr int kPad = 2;                     // empty border, source pixels
constexpr int kCells = 16 + 2 * kPad;       // working grid, source pixels
constexpr int kSub = 8;                     // field samples per source pixel
constexpr int kField = kCells * kSub;
constexpr double kStep = 0.2;               // spacing of outline points
constexpr double kPi = 3.14159265358979323846;

// Edge field.
constexpr double kAxisContrast = 0.5;       // coverage step across a pixel that marks an edge through it
constexpr double kAxisSame = 0.07;          // pixels along one straight edge share a coverage within one 4-bit step
constexpr int kRunMin = 3;                  // shortest exact horizontal or vertical edge, source pixels
constexpr double kRidgeMin = 0.02;          // coverage difference that counts as more or less than both neighbours
constexpr int kSmoothSteps = 8;
constexpr double kSmoothSigma = 0.14;
constexpr double kSmoothGain = 6.0;
constexpr double kContourBlur = 0.6;        // field samples; removes the sample stairs before contouring

// Corners.
constexpr double kWideLo = 0.3, kWideHi = 0.9;   // chords this far before and after a point give its two directions
constexpr double kWideDeg = 48.0;                // a corner turns at least this much
constexpr double kDetectSigma = 0.3;             // low-pass of the outline used only for finding corners
constexpr double kUturnDeg = 135.0, kUturnFarDeg = 150.0;   // a turn this large is the end of a stroke
constexpr double kUturnFarLo = 0.8, kUturnFarHi = 1.4;      // its side directions are read this far away
constexpr double kCornerSep = 0.5;               // least distance between corners along the outline
constexpr double kStrongDeg = 85.0;              // a corner between two curves survives only above this turn

// Lines and curves.
constexpr double kEndTrim = 0.6;            // stretch beside a corner that does not vote on the run's shape
constexpr double kLineDev = 0.22;           // a line stays within this of its least-squares line
constexpr double kLineSag = 0.045, kLineSagAxis = 0.08;   // and bends less than this (second: near horizontal/vertical)
constexpr double kLineMin = 0.5, kDiagMin = 1.5;          // least length (second: lines that are not horizontal/vertical)
constexpr double kLineLong = 3.0;           // a shorter line needs a real corner at one end ...
constexpr double kLineCornerDeg = 65.0;     // ... one that turns at least this much
constexpr double kAxisDeg = 6.0;            // lines this close to horizontal or vertical become exactly so
constexpr double kJointMin = 1.6, kJointRest = 0.8;       // a straight start of a curved run this long is split off
constexpr double kCornerReach = 0.5;        // a rebuilt corner stays this close to the detected one
constexpr double kTaubin = -1.03;           // second, inflating pass that keeps a low-pass from shrinking the outline
constexpr double kControlSpacing = 1.6;     // a fitted curve has one control point about every this far
constexpr double kFitTolerance = 0.18;      // control points are added while the curve strays further than this
constexpr double kFairness = 0.05;          // weight of the penalty on changes of bending
constexpr int kClosedControlMin = 6;        // fewest control points of a closed curve

// Dents.
constexpr double kDentMinDeg = 12.0, kDentDeg = 80.0;   // a dent turns back at least and less than this in all ...
constexpr double kDentNet = 20.0;           // ... the outline's direction either side of it differs by less than this ...
constexpr double kDentDepth = 0.5;          // ... and it is no deeper than this ...
constexpr double kDentChord = 1.0;          // ... below a chord reaching this far either side of it
constexpr double kDentFill = 0.6;           // it is bridged with chords reaching this far either side of a point ...
constexpr int kDentRounds = 8;              // ... in this many rounds

// Stroke ends.
constexpr double kFaceMin = 0.6, kFaceMax = 2.3;   // two corners this far apart ...
constexpr double kFacePath = 1.7;                  // ... joined by an outline at most this many times longer ...
constexpr double kFaceTurn = 130.0;                // ... across which the outline reverses by at least this ...
constexpr double kFaceDepth = 1.6;                 // ... with source ink this far behind them
constexpr double kFaceAxisDeg = 25.0;              // an end this close to horizontal or vertical is cut exactly so
constexpr double kFaceReach = 0.6;                 // the corners of a flat end may move this far

// Safety net.
constexpr double kMaxCellChange = 0.30;     // a drawn outline may not move a source pixel further than this from its coverage
constexpr int kRepairRounds = 4;
constexpr double kSpeckArea = 0.2;          // loops with less area than this are specks of the reconstruction

// Levelling.
constexpr double kLineGap = 0.1;            // tops or bottoms within this of each other form a font line ...
constexpr int kLineMembers = 5;             // ... when at least this many shapes share it
constexpr double kLineMerge = 0.5;          // a line this close to one kLineDominance times more popular is dropped
constexpr int kLineDominance = 4;
constexpr double kSnapReach = 0.6;          // a shape is moved onto a line this near ...
constexpr double kSnapStretch = 0.08;       // ... if its height changes by no more than this fraction

constexpr int kScanLines = 8;               // scan lines per pixel row in the fill

struct Pt {
    double x = 0.0, y = 0.0;
};
Pt operator+(Pt a, Pt b) { return {a.x + b.x, a.y + b.y}; }
Pt operator-(Pt a, Pt b) { return {a.x - b.x, a.y - b.y}; }
Pt operator*(Pt a, double s) { return {a.x * s, a.y * s}; }
double Dot(Pt a, Pt b) { return a.x * b.x + a.y * b.y; }
double Length(Pt a) { return std::hypot(a.x, a.y); }

using Loop = std::vector<Pt>;
using Grid = std::array<double, kCells * kCells>;   // coverage 0..1 of the working grid
using Field = std::vector<double>;                  // kField x kField samples

int Mod(long long i, int n) { return static_cast<int>(((i % n) + n) % n); }
long long RoundHalfEven(double v) { return static_cast<long long>(std::nearbyint(v)); }
int Steps(double length) { return static_cast<int>(std::max<long long>(1, RoundHalfEven(length / kStep))); }
double Sign(double v) { return v > 0 ? 1.0 : v < 0 ? -1.0 : 0.0; }
double SignOrOne(double v) { return v < 0 ? -1.0 : 1.0; }
double Clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }

// Angle in degrees between two directions.
double TurnDegrees(Pt a, Pt b) {
    return std::fabs(std::atan2(a.x * b.y - a.y * b.x, a.x * b.x + a.y * b.y) * (180.0 / kPi));
}

std::vector<double> GaussKernel(double sigma) {
    const int r = std::max(1, static_cast<int>(std::ceil(3 * sigma)));
    std::vector<double> g(2 * r + 1);
    double sum = 0.0;
    for (int i = -r; i <= r; ++i) sum += g[i + r] = std::exp(-static_cast<double>(i * i) / (2 * sigma * sigma));
    for (auto& v : g) v /= sum;
    return g;
}

// Separable Gaussian blur of a square image; the border repeats the edge samples.
void Blur(Field& a, int n, double sigma) {
    const auto g = GaussKernel(sigma);
    const int r = static_cast<int>(g.size() / 2);
    Field t(a.size());
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            double s = 0.0;
            for (int i = -r; i <= r; ++i) s += g[i + r] * a[y * n + std::clamp(x + i, 0, n - 1)];
            t[y * n + x] = s;
        }
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            double s = 0.0;
            for (int i = -r; i <= r; ++i) s += g[i + r] * t[std::clamp(y + i, 0, n - 1) * n + x];
            a[y * n + x] = s;
        }
}

// ---------------------------------------------------------------------------------------------
// 1. Edge field

// Signed distance from a straight edge to the pixel centre (positive when the centre lies outside
// the ink) for an edge with unit outward normal (nx, ny) that leaves the fraction a of the pixel
// covered. The ink is where n.p < -offset.
double EdgeOffset(double a, double nx, double ny) {
    const double hi = std::max(std::fabs(nx), std::fabs(ny)), lo = std::min(std::fabs(nx), std::fabs(ny));
    const double a1 = 0.5 * lo / std::max(hi, 1e-9);
    if (a < a1) return 0.5 * (hi + lo) - std::sqrt(2 * hi * lo * a);
    if (a < 1 - a1) return (0.5 - a) * hi;
    return -0.5 * (hi + lo) + std::sqrt(2 * hi * lo * Clamp01(1 - a));
}

struct EdgeFieldResult {
    Field Samples;
    std::array<bool, kCells * kCells> Locked{};   // pixels whose exact horizontal or vertical edge is final
};

EdgeFieldResult EdgeField(const Grid& a) {
    const auto at = [&](int y, int x) { return (y < 0 || x < 0 || y >= kCells || x >= kCells) ? 0.0 : a[y * kCells + x]; };
    std::array<double, kCells * kCells> nx{}, ny{};
    std::array<bool, kCells * kCells> axis{}, part{};
    for (int y = 0; y < kCells; ++y)
        for (int x = 0; x < kCells; ++x) {
            const int i = y * kCells + x;
            part[i] = a[i] > 0 && a[i] < 1;
            // Outward normal from the coverage gradient (Sobel).
            const double gx = -((at(y - 1, x + 1) + 2 * at(y, x + 1) + at(y + 1, x + 1)) -
                                (at(y - 1, x - 1) + 2 * at(y, x - 1) + at(y + 1, x - 1)));
            const double gy = -((at(y + 1, x - 1) + 2 * at(y + 1, x) + at(y + 1, x + 1)) -
                                (at(y - 1, x - 1) + 2 * at(y - 1, x) + at(y - 1, x + 1)));
            const double n = std::hypot(gx, gy);
            const bool flat = n < 1e-6;
            nx[i] = flat ? 0.0 : gx / std::max(n, 1e-9);
            ny[i] = flat ? 1.0 : gy / std::max(n, 1e-9);
        }
    // Grid-fitted stems and bars: a row or column of at least kRunMin partly covered pixels with
    // the same coverage, ink on one side and none on the other, is one straight edge. Those
    // pixels receive exactly that edge and are not smoothed later.
    for (const bool vertical : {true, false}) {
        const auto cell = [&](int along, int across) { return vertical ? along * kCells + across : across * kCells + along; };
        const auto step = [&](int i) {
            const int y = i / kCells, x = i % kCells;
            return vertical ? at(y, x - 1) - at(y, x + 1) : at(y - 1, x) - at(y + 1, x);
        };
        const auto candidate = [&](int i) { return part[i] && std::fabs(step(i)) > kAxisContrast; };
        std::array<bool, kCells * kCells> run{};
        for (int across = 0; across < kCells; ++across) {
            int along = 0;
            while (along < kCells) {
                const int first = cell(along, across);
                if (!candidate(first)) { ++along; continue; }
                int end = along;
                while (end + 1 < kCells) {
                    const int next = cell(end + 1, across);
                    if (!candidate(next) || std::fabs(a[next] - a[first]) > kAxisSame || step(next) * step(first) <= 0) break;
                    ++end;
                }
                if (end - along + 1 >= kRunMin)
                    for (int k = along; k <= end; ++k) run[cell(k, across)] = true;
                along = end + 1;
            }
        }
        for (int i = 0; i < kCells * kCells; ++i) {
            if (!run[i] || axis[i]) continue;
            nx[i] = vertical ? Sign(step(i)) : 0.0;
            ny[i] = vertical ? 0.0 : Sign(step(i));
            axis[i] = true;
        }
    }
    EdgeFieldResult result;
    result.Samples.assign(static_cast<std::size_t>(kField) * kField, 0.0);
    for (int y = 0; y < kCells; ++y)
        for (int x = 0; x < kCells; ++x) {
            const int i = y * kCells + x;
            const double c = a[i];
            const double up = at(y - 1, x), dn = at(y + 1, x), lf = at(y, x - 1), rt = at(y, x + 1);
            // A pixel with more ink than both neighbours on one axis is a thin stroke, one with
            // less than both a thin gap: two parallel edges instead of one. The stronger reading
            // of the two axes wins, unless the other axis already runs from ink to empty.
            const double strength[4] = {std::max(c - std::max(up, dn), 0.0), std::max(std::min(up, dn) - c, 0.0),
                                        std::max(c - std::max(lf, rt), 0.0), std::max(std::min(lf, rt) - c, 0.0)};
            int kind = 0;
            for (int k = 1; k < 4; ++k)
                if (strength[k] > strength[kind]) kind = k;
            const bool plain = kind < 2 ? std::fabs(lf - rt) > 0.5 : std::fabs(up - dn) > 0.5;
            const bool twoEdges = part[i] && strength[kind] > kRidgeMin && !plain;
            result.Locked[i] = axis[i] && part[i] && !twoEdges;
            const double offset = EdgeOffset(c, nx[i], ny[i]);
            const double n0 = kind < 2 ? up : lf, n1 = kind < 2 ? dn : rt;
            double centre = 0.0;
            if (kind % 2 == 0) {      // thin stroke, pushed toward the neighbour with more ink
                const double total = n0 + n1;
                if (total > 0) centre = 0.5 * (1 - c) * (n1 - n0) / std::max(total, 1e-9);
            } else {                  // thin gap, pushed toward the emptier neighbour
                const double e0 = 1 - n0, e1 = 1 - n1, total = e0 + e1;
                if (total > 0) centre = 0.5 * c * (e1 - e0) / std::max(total, 1e-9);
            }
            for (int sy = 0; sy < kSub; ++sy)
                for (int sx = 0; sx < kSub; ++sx) {
                    const double px = (sx + 0.5) / kSub - 0.5, py = (sy + 0.5) / kSub - 0.5;
                    double value;
                    if (c <= 0) value = 0.0;
                    else if (c >= 1) value = 1.0;
                    else if (twoEdges) {
                        const double s = kind < 2 ? py : px;
                        value = kind % 2 == 0 ? Clamp01(0.5 + (0.5 * c - std::fabs(s - centre)) * kSub)
                                              : 1 - Clamp01(0.5 + (0.5 * (1 - c) - std::fabs(s - centre)) * kSub);
                    } else {
                        value = Clamp01(0.5 + (-offset - (nx[i] * px + ny[i] * py)) * kSub);
                    }
                    result.Samples[static_cast<std::size_t>(y * kSub + sy) * kField + (x * kSub + sx)] = value;
                }
        }
    return result;
}

// ---------------------------------------------------------------------------------------------
// 2. Area-constrained smoothing

// Blur, then give each source pixel the one offset that restores its coverage. Full, empty and
// locked pixels keep their samples.
void SmoothField(Field& u, const Grid& a, const std::array<bool, kCells * kCells>& locked) {
    const Field original = u;
    std::array<double, kSub * kSub> v{};
    for (int step = 0; step < kSmoothSteps; ++step) {
        Field blurred = u;
        Blur(blurred, kField, kSmoothSigma * kSub);
        for (int cy = 0; cy < kCells; ++cy)
            for (int cx = 0; cx < kCells; ++cx) {
                const int i = cy * kCells + cx;
                const double target = a[i];
                const auto sample = [&](int sy, int sx) -> std::size_t {
                    return static_cast<std::size_t>(cy * kSub + sy) * kField + (cx * kSub + sx);
                };
                if (target <= 0 || target >= 1 || locked[i]) {
                    for (int sy = 0; sy < kSub; ++sy)
                        for (int sx = 0; sx < kSub; ++sx)
                            u[sample(sy, sx)] = target <= 0 ? 0.0 : target >= 1 ? 1.0 : original[sample(sy, sx)];
                    continue;
                }
                for (int sy = 0; sy < kSub; ++sy)
                    for (int sx = 0; sx < kSub; ++sx) v[sy * kSub + sx] = blurred[sample(sy, sx)];
                const auto mean = [&](double t) {
                    double s = 0.0;
                    for (const double value : v) s += Clamp01(0.5 + (value + t - 0.5) * kSmoothGain);
                    return s / (kSub * kSub);
                };
                double t = 0.0;
                if (std::fabs(mean(0.0) - target) >= 1e-9) {
                    double lo = -1.5, hi = 1.5;
                    for (int k = 0; k < 18; ++k) {
                        const double mid = (lo + hi) / 2;
                        if (mean(mid) < target) lo = mid; else hi = mid;
                    }
                    t = (lo + hi) / 2;
                }
                for (int sy = 0; sy < kSub; ++sy)
                    for (int sx = 0; sx < kSub; ++sx)
                        u[sample(sy, sx)] = Clamp01(0.5 + (v[sy * kSub + sx] + t - 0.5) * kSmoothGain);
            }
    }
}

// ---------------------------------------------------------------------------------------------
// 3. Contours

// Closed 0.5 contours of a square field, in sample coordinates, with the inside on the left of
// the direction of travel.
std::vector<Loop> Contours(const Field& f, int n) {
    constexpr double iso = 0.5;
    const auto value = [&](int y, int x) { return f[static_cast<std::size_t>(y) * n + x]; };
    const auto inside = [&](int y, int x) { return value(y, x) > iso; };
    // An edge of the sample grid is named by its kind (0 horizontal, 1 vertical) and its first sample.
    const auto key = [&](int kind, int y, int x) { return (static_cast<long long>(kind) * n + y) * n + x; };
    const auto cross = [&](int y0, int x0, int y1, int x1) {
        const double a = value(y0, x0), c = value(y1, x1), t = (iso - a) / (c - a);
        return Pt{x0 + t * (x1 - x0), y0 + t * (y1 - y0)};
    };
    struct Segment {
        long long From, To;
        Pt Start;
        bool Used = false;
    };
    std::vector<Segment> segments;
    std::map<long long, std::size_t> byStart;
    enum Side { T, R, B, L };
    for (int y = 0; y + 1 < n; ++y)
        for (int x = 0; x + 1 < n; ++x) {
            const bool tl = inside(y, x), tr = inside(y, x + 1), br = inside(y + 1, x + 1), bl = inside(y + 1, x);
            const int code = tl * 8 + tr * 4 + br * 2 + bl;
            if (code == 0 || code == 15) continue;
            const long long keys[4] = {key(0, y, x), key(1, y, x + 1), key(0, y + 1, x), key(1, y, x)};
            const auto point = [&](Side side) {
                switch (side) {
                case T: return cross(y, x, y, x + 1);
                case R: return cross(y, x + 1, y + 1, x + 1);
                case B: return cross(y + 1, x, y + 1, x + 1);
                default: return cross(y, x, y + 1, x);
                }
            };
            std::pair<Side, Side> pairs[2];
            int count = 1;
            switch (code) {
            case 1: pairs[0] = {L, B}; break;
            case 2: pairs[0] = {B, R}; break;
            case 3: pairs[0] = {L, R}; break;
            case 4: pairs[0] = {R, T}; break;
            case 6: pairs[0] = {B, T}; break;
            case 7: pairs[0] = {L, T}; break;
            case 8: pairs[0] = {T, L}; break;
            case 9: pairs[0] = {T, B}; break;
            case 11: pairs[0] = {T, R}; break;
            case 12: pairs[0] = {R, L}; break;
            case 13: pairs[0] = {R, B}; break;
            case 14: pairs[0] = {B, L}; break;
            default: {
                // Saddle: the mean of the four samples decides which diagonal is joined.
                const bool centre = (value(y, x) + value(y, x + 1) + value(y + 1, x) + value(y + 1, x + 1)) / 4 > iso;
                count = 2;
                if (code == 5) {
                    if (centre) { pairs[0] = {L, T}; pairs[1] = {R, B}; }
                    else { pairs[0] = {L, B}; pairs[1] = {R, T}; }
                } else {
                    if (centre) { pairs[0] = {T, L}; pairs[1] = {B, R}; }
                    else { pairs[0] = {T, R}; pairs[1] = {B, L}; }
                }
            }
            }
            for (int k = 0; k < count; ++k) {
                const auto found = byStart.find(keys[pairs[k].first]);
                const Segment segment{keys[pairs[k].first], keys[pairs[k].second], point(pairs[k].first)};
                if (found != byStart.end()) segments[found->second] = segment;
                else { byStart[segment.From] = segments.size(); segments.push_back(segment); }
            }
        }
    std::vector<Loop> loops;
    for (std::size_t first = 0; first < segments.size(); ++first) {
        if (segments[first].Used) continue;
        Loop loop;
        long long at = segments[first].From;
        for (;;) {
            const auto found = byStart.find(at);
            if (found == byStart.end() || segments[found->second].Used) break;
            auto& segment = segments[found->second];
            segment.Used = true;
            loop.push_back(segment.Start);
            at = segment.To;
        }
        if (loop.size() >= 4) loops.push_back(std::move(loop));
    }
    return loops;
}

// The outline again with points at even spacing of about `step`.
Loop Resample(const Loop& loop, double step) {
    const std::size_t count = loop.size();
    std::vector<double> s(count + 1, 0.0);
    for (std::size_t i = 0; i < count; ++i) s[i + 1] = s[i] + Length(loop[(i + 1) % count] - loop[i]);
    const double total = s[count];
    const int n = static_cast<int>(std::max<long long>(8, RoundHalfEven(total / step)));
    Loop out(n);
    for (int j = 0; j < n; ++j) {
        const double t = j * total / n;
        std::size_t k = static_cast<std::size_t>(std::upper_bound(s.begin(), s.end(), t) - s.begin());
        k = std::min(std::max<std::size_t>(k, 1), count) - 1;
        const Pt a = loop[k], b = loop[(k + 1) % count];
        const double span = s[k + 1] - s[k];
        const double f = span > 0 ? (t - s[k]) / span : 0.0;
        out[j] = {a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// 4. Structure

// Low-pass of a closed outline, followed by an inflating pass so that it does not shrink.
Loop SmoothClosed(const Loop& p, double sigmaPoints, int passes) {
    const auto g = GaussKernel(sigmaPoints);
    const int r = static_cast<int>(g.size() / 2), n = static_cast<int>(p.size());
    Loop q = p, sm(p.size());
    for (int pass = 0; pass < passes; ++pass)
        for (const double factor : {1.0, kTaubin}) {
            for (int i = 0; i < n; ++i) {
                Pt s;
                for (int k = 0; k < static_cast<int>(g.size()); ++k) s = s + q[Mod(i - (r - k), n)] * g[k];
                sm[i] = s;
            }
            for (int i = 0; i < n; ++i) q[i] = q[i] + (sm[i] - q[i]) * factor;
        }
    return q;
}

// Signed turning angle of a closed outline at each point, lightly averaged.
std::vector<double> SignedTurns(const Loop& p) {
    const int n = static_cast<int>(p.size());
    std::vector<double> raw(n), t(n);
    for (int i = 0; i < n; ++i) {
        const Pt a = p[i] - p[Mod(i - 1, n)], b = p[Mod(i + 1, n)] - p[i];
        raw[i] = std::atan2(a.x * b.y - a.y * b.x, a.x * b.x + a.y * b.y) * (180.0 / kPi);
    }
    for (int i = 0; i < n; ++i) t[i] = (raw[Mod(i - 1, n)] + 2 * raw[i] + raw[Mod(i + 1, n)]) / 4;
    return t;
}

double SumAround(const std::vector<double>& t, int first, int last) {
    const int n = static_cast<int>(t.size());
    double sum = 0.0;
    for (int i = first; i <= last; ++i) sum += t[Mod(i, n)];
    return sum;
}

struct TurnStretch {
    int First = 0, Last = 0;   // Last may run past the end of the outline
    double Total = 0.0;
};

// Maximal stretches of one turning direction round a closed outline.
std::vector<TurnStretch> TurnStretches(const std::vector<double>& t) {
    const int n = static_cast<int>(t.size());
    std::vector<int> changes;
    for (int i = 0; i < n; ++i) {
        const double here = Sign(t[i]), before = Sign(t[Mod(i - 1, n)]);
        if (here != 0 && before != 0 && here != before) changes.push_back(i);
    }
    if (changes.empty()) return {{0, n - 1, SumAround(t, 0, n - 1)}};
    std::vector<TurnStretch> out;
    for (std::size_t k = 0; k < changes.size(); ++k) {
        const int first = changes[k], next = k + 1 < changes.size() ? changes[k + 1] : changes[0] + n;
        out.push_back({first, next - 1, SumAround(t, first, next - 1)});
    }
    return out;
}

// A shallow dent in an outline that otherwise bends one way - the nick where a bowl meets a stem,
// or a wobble of the reconstruction - is bridged: its points are laid on the chord across it. A
// dent turns against the outline's own sense by a limited amount, the outline carries on in the
// same direction after it, and it is shallow. Concave corners, junctions and S-bends turn more,
// stay turned or go deeper, and are left alone.
Loop FillDents(const Loop& p) {
    const int n = static_cast<int>(p.size());
    const int reach = Steps(kDentChord), fill = Steps(kDentFill);
    if (n < 6 * reach) return p;
    const auto t = SignedTurns(SmoothClosed(p, kDetectSigma / kStep, 1));
    const double sense = Sign(SumAround(t, 0, n - 1));
    if (sense == 0) return p;
    Loop q = p;
    for (const auto& stretch : TurnStretches(t)) {
        const double total = stretch.Total;
        if (Sign(total) == sense || std::fabs(total) < kDentMinDeg || std::fabs(total) >= kDentDeg ||
            stretch.Last - stretch.First + 1 > n / 3)
            continue;
        if (SumAround(t, stretch.First - reach, stretch.Last + reach) * sense < -kDentNet) continue;
        const Pt a = p[Mod(stretch.First - reach, n)], chord = p[Mod(stretch.Last + reach, n)] - a;
        const double chordLength = std::max(Length(chord), 1e-9);
        double depth = -1e300;
        for (int i = stretch.First - reach; i <= stretch.Last + reach; ++i) {
            const Pt v = p[Mod(i, n)] - a;
            depth = std::max(depth, (chord.x * v.y - chord.y * v.x) * sense / chordLength);
        }
        if (depth > kDentDepth) continue;
        const int first = stretch.First - fill, count = stretch.Last - stretch.First + 1 + 2 * fill;
        std::vector<Pt> moved(count);
        for (int round = 0; round < kDentRounds; ++round) {
            for (int k = 0; k < count; ++k) {
                const int i = first + k;
                const Pt from = q[Mod(i - fill, n)], to = q[Mod(i + fill, n)], c = q[Mod(i, n)];
                const Pt span = to - from, v = c - from;
                moved[k] = (span.x * v.y - span.y * v.x) * sense > 0
                               ? from + span * (Dot(v, span) / std::max(Dot(span, span), 1e-12))
                               : c;
            }
            for (int k = 0; k < count; ++k) q[Mod(first + k, n)] = moved[k];
        }
    }
    return q;
}

// Solves m x = rhs in place by Gaussian elimination with pivoting; rhs holds `columns` right-hand
// sides side by side. Returns false when the system is singular.
bool SolveLinear(std::vector<double>& m, std::vector<double>& rhs, int size, int columns) {
    for (int k = 0; k < size; ++k) {
        int pivot = k;
        for (int r = k + 1; r < size; ++r)
            if (std::fabs(m[r * size + k]) > std::fabs(m[pivot * size + k])) pivot = r;
        if (std::fabs(m[pivot * size + k]) < 1e-14) return false;
        if (pivot != k) {
            for (int c = 0; c < size; ++c) std::swap(m[k * size + c], m[pivot * size + c]);
            for (int c = 0; c < columns; ++c) std::swap(rhs[k * columns + c], rhs[pivot * columns + c]);
        }
        for (int r = k + 1; r < size; ++r) {
            const double f = m[r * size + k] / m[k * size + k];
            if (f == 0.0) continue;
            for (int c = k; c < size; ++c) m[r * size + c] -= f * m[k * size + c];
            for (int c = 0; c < columns; ++c) rhs[r * columns + c] -= f * rhs[k * columns + c];
        }
    }
    for (int k = size - 1; k >= 0; --k)
        for (int c = 0; c < columns; ++c) {
            double v = rhs[k * columns + c];
            for (int j = k + 1; j < size; ++j) v -= m[k * size + j] * rhs[j * columns + c];
            rhs[k * columns + c] = v / m[k * size + k];
        }
    return true;
}

// The four non-zero values of a clamped uniform cubic B-spline basis with `controls` control
// points at u in [0, 1]; `first` receives the index of the control point of the first value.
std::array<double, 4> ClampedBasis(double u, int controls, int* first) {
    const int spans = controls - 3;
    const auto knot = [&](int i) { return i <= 3 ? 0.0 : i - 3 >= spans ? 1.0 : (i - 3) * (1.0 / spans); };
    u = std::min(std::max(u, 0.0), 1 - 1e-12);
    int span = 3;
    while (span < controls - 1 && u >= knot(span + 1)) ++span;
    std::array<double, 4> value{1.0, 0.0, 0.0, 0.0};
    double left[4], right[4];
    for (int j = 1; j <= 3; ++j) {
        left[j] = u - knot(span + 1 - j);
        right[j] = knot(span + j) - u;
        double saved = 0.0;
        for (int r = 0; r < j; ++r) {
            const double temp = value[r] / (right[r + 1] + left[j - r]);
            value[r] = saved + right[r + 1] * temp;
            saved = left[j - r] * temp;
        }
        value[j] = saved;
    }
    *first = span - 3;
    return value;
}

// A curved run as one fair curve: a cubic B-spline with few control points, least squares through
// the run's points with a penalty on changes of bending. The curve starts and ends exactly at the
// run's end points. Where an end joins a straight line without a corner, the curve leaves in that
// line's direction of travel (startTangent, endTangent). Control points are added only while the
// curve strays further than kFitTolerance from the points.
std::vector<Pt> FitOpen(const std::vector<Pt>& pts, const Pt* startTangent, const Pt* endTangent) {
    const int m = static_cast<int>(pts.size());
    if (m < 4) return pts;
    std::vector<double> s(m, 0.0);
    for (int i = 1; i < m; ++i) s[i] = s[i - 1] + Length(pts[i] - pts[i - 1]);
    const double total = s[m - 1];
    if (total < 1e-9) return pts;
    const Pt c0 = pts.front(), c1 = pts.back();
    int controls = static_cast<int>(std::min<long long>(std::max<long long>(4, RoundHalfEven(total / kControlSpacing) + 3),
                                                        std::max(4, m - 1)));
    struct Unknown {
        int Control;
        Pt Direction;
    };
    for (;;) {
        // Unknowns: two numbers for each interior control point, or one where the point is tied
        // to an end tangent.
        std::vector<Unknown> unknowns;
        std::vector<Pt> base(controls);
        base.front() = c0;
        base.back() = c1;
        for (int k = 1; k < controls - 1; ++k) {
            if (k == 1 && startTangent) { unknowns.push_back({k, *startTangent}); base[k] = c0; }
            else if (k == controls - 2 && endTangent) { unknowns.push_back({k, *endTangent * -1.0}); base[k] = c1; }
            else { unknowns.push_back({k, {1.0, 0.0}}); unknowns.push_back({k, {0.0, 1.0}}); }
        }
        const int size = static_cast<int>(unknowns.size());
        std::vector<std::vector<int>> ofControl(controls);
        for (int i = 0; i < size; ++i) ofControl[unknowns[i].Control].push_back(i);
        std::vector<double> normal(static_cast<std::size_t>(size) * size, 0.0), rhs(size, 0.0);
        // One equation: the sum of weight[k] * control[first + k] along `axis` equals target.
        const auto add = [&](int first, const double* weight, int count, int axis, double target) {
            int index[8];
            double value[8];
            int used = 0;
            for (int k = 0; k < count; ++k) {
                const Pt fixed = base[first + k];
                target -= weight[k] * (axis == 0 ? fixed.x : fixed.y);
                for (const int unknown : ofControl[first + k]) {
                    const Pt d = unknowns[unknown].Direction;
                    index[used] = unknown;
                    value[used++] = weight[k] * (axis == 0 ? d.x : d.y);
                }
            }
            for (int a = 0; a < used; ++a) {
                rhs[index[a]] += value[a] * target;
                for (int b = 0; b < used; ++b) normal[static_cast<std::size_t>(index[a]) * size + index[b]] += value[a] * value[b];
            }
        };
        std::vector<std::array<double, 4>> basis(m);
        std::vector<int> firstControl(m);
        for (int i = 0; i < m; ++i) basis[i] = ClampedBasis(s[i] / total, controls, &firstControl[i]);
        const double fair = std::sqrt(kFairness * m / controls);
        const double bend[3] = {fair, -2 * fair, fair};
        for (int axis = 0; axis < 2; ++axis) {
            for (int i = 0; i < m; ++i)
                add(firstControl[i], basis[i].data(), 4, axis, axis == 0 ? pts[i].x : pts[i].y);
            for (int j = 0; j + 2 < controls; ++j) add(j, bend, 3, axis, 0.0);
        }
        if (!SolveLinear(normal, rhs, size, 1)) return pts;
        std::vector<Pt> control = base;
        for (int i = 0; i < size; ++i) control[unknowns[i].Control] = control[unknowns[i].Control] + unknowns[i].Direction * rhs[i];
        std::vector<Pt> out(m);
        for (int i = 0; i < m; ++i) {
            Pt point;
            for (int k = 0; k < 4; ++k) point = point + control[firstControl[i] + k] * basis[i][k];
            out[i] = point;
        }
        out.front() = c0;
        out.back() = c1;
        double worst = 0.0;
        for (int i = 0; i < m; ++i) worst = std::max(worst, Length(out[i] - pts[i]));
        if (worst <= kFitTolerance || controls >= m - 1) return out;
        controls = std::min(m - 1, controls + std::max(1, controls / 3));
    }
}

// A closed outline without corners as one fair closed curve (periodic cubic B-spline).
Loop FitClosed(const Loop& p) {
    const int n = static_cast<int>(p.size());
    std::vector<double> s(n + 1, 0.0);
    for (int i = 0; i < n; ++i) s[i + 1] = s[i] + Length(p[(i + 1) % n] - p[i]);
    const double total = s[n];
    int controls = static_cast<int>(std::max<long long>(kClosedControlMin, RoundHalfEven(total / kControlSpacing)));
    if (n < controls + 2 || total < 1e-9) return p;
    for (;;) {
        std::vector<double> normal(static_cast<std::size_t>(controls) * controls, 0.0), rhs(static_cast<std::size_t>(controls) * 2, 0.0);
        std::vector<std::array<double, 4>> basis(n);
        std::vector<int> firstControl(n);
        for (int i = 0; i < n; ++i) {
            const double x = s[i] / total * controls;
            const int cell = static_cast<int>(std::floor(x));
            const double f = x - cell;
            basis[i] = {(1 - f) * (1 - f) * (1 - f) / 6, (3 * f * f * f - 6 * f * f + 4) / 6,
                        (-3 * f * f * f + 3 * f * f + 3 * f + 1) / 6, f * f * f / 6};
            firstControl[i] = cell - 1;
            for (int a = 0; a < 4; ++a) {
                const int ia = Mod(cell - 1 + a, controls);
                rhs[ia * 2] += basis[i][a] * p[i].x;
                rhs[ia * 2 + 1] += basis[i][a] * p[i].y;
                for (int b = 0; b < 4; ++b)
                    normal[static_cast<std::size_t>(ia) * controls + Mod(cell - 1 + b, controls)] += basis[i][a] * basis[i][b];
            }
        }
        const double fair = std::sqrt(kFairness * n / controls);
        const double bend[3] = {fair, -2 * fair, fair};
        for (int j = 0; j < controls; ++j)
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    normal[static_cast<std::size_t>(Mod(j + a, controls)) * controls + Mod(j + b, controls)] += bend[a] * bend[b];
        if (!SolveLinear(normal, rhs, controls, 2)) return p;
        Loop out(n);
        double worst = 0.0;
        for (int i = 0; i < n; ++i) {
            Pt point;
            for (int k = 0; k < 4; ++k) {
                const int index = Mod(firstControl[i] + k, controls);
                point = point + Pt{rhs[index * 2], rhs[index * 2 + 1]} * basis[i][k];
            }
            out[i] = point;
            worst = std::max(worst, Length(point - p[i]));
        }
        if (worst <= kFitTolerance || controls >= n - 2) return out;
        controls = std::min(n - 2, controls + std::max(1, controls / 3));
    }
}

enum class Axis { None, Horizontal, Vertical };

struct Line {
    Pt Point, Direction;
    Axis Snapped = Axis::None;
};

struct LineFit {
    Line Fitted;
    double Deviation = 0.0;   // largest distance of a point from the line
    double Sagitta = 0.0;     // systematic bend: wobble averages out of it, an arc does not
    bool IsLine() const {
        return Deviation < kLineDev && Sagitta < (Fitted.Snapped != Axis::None ? kLineSagAxis : kLineSag);
    }
};

// Least-squares line through points first..last-1, in the direction of travel.
LineFit FitLine(const std::vector<Pt>& pts, std::size_t first, std::size_t last) {
    const std::size_t count = last - first;
    Pt c;
    for (std::size_t i = first; i < last; ++i) c = c + pts[i];
    c = c * (1.0 / count);
    double sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (std::size_t i = first; i < last; ++i) {
        const Pt v = pts[i] - c;
        sxx += v.x * v.x; sxy += v.x * v.y; syy += v.y * v.y;
    }
    const double theta = 0.5 * std::atan2(2 * sxy, sxx - syy);
    Pt d{std::cos(theta), std::sin(theta)};
    if (Dot(pts[last - 1] - pts[first], d) < 0) d = d * -1.0;
    LineFit fit;
    double angle = std::fmod(std::atan2(d.y, d.x) * (180.0 / kPi), 180.0);
    if (angle < 0) angle += 180.0;
    if (std::min(angle, 180.0 - angle) < kAxisDeg) { fit.Fitted.Snapped = Axis::Horizontal; d = {SignOrOne(d.x), 0.0}; }
    else if (std::fabs(angle - 90.0) < kAxisDeg) { fit.Fitted.Snapped = Axis::Vertical; d = {0.0, SignOrOne(d.y)}; }
    fit.Fitted.Point = c;
    fit.Fitted.Direction = d;
    double half = 1e-9;
    for (std::size_t i = first; i < last; ++i) {
        const Pt v = pts[i] - c;
        fit.Deviation = std::max(fit.Deviation, std::fabs(Dot(v, {-d.y, d.x})));
        half = std::max(half, std::fabs(Dot(v, d)));
    }
    if (count >= 4) {
        // Quadratic coefficient of the least-squares parabola through the deviations.
        double s[5] = {}, t[3] = {};
        for (std::size_t i = first; i < last; ++i) {
            const Pt v = pts[i] - c;
            const double x = Dot(v, d) / half, y = Dot(v, {-d.y, d.x});
            double power = 1.0;
            for (int k = 0; k < 5; ++k) { s[k] += power; if (k < 3) t[k] += power * y; power *= x; }
        }
        const double m[3][3] = {{s[4], s[3], s[2]}, {s[3], s[2], s[1]}, {s[2], s[1], s[0]}};
        const auto det3 = [](const double q[3][3]) {
            return q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) - q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0]) +
                   q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0]);
        };
        const double det = det3(m);
        if (std::fabs(det) > 1e-12) {
            const double top[3][3] = {{t[2], s[3], s[2]}, {t[1], s[2], s[1]}, {t[0], s[1], s[0]}};
            fit.Sagitta = std::fabs(det3(top) / det);
        }
    }
    return fit;
}

struct Corners {
    std::vector<int> At;
    std::set<int> Faces;                 // corners that start the flat end of a stroke
    std::map<int, double> Strength;      // how sharply the outline turns at each corner
};

std::vector<double> Turns(const Loop& p, int lo, int hi) {
    const int n = static_cast<int>(p.size());
    std::vector<double> t(n);
    for (int i = 0; i < n; ++i)
        t[i] = TurnDegrees(p[Mod(i - lo, n)] - p[Mod(i - hi, n)], p[Mod(i + hi, n)] - p[Mod(i + lo, n)]);
    return t;
}

// A corner is where the outline's direction a little before and a little after a point differ by
// more than kWideDeg, measured on chords that skip the rounding and wobble of the start contour
// right at the point. Where the outline turns right round, which is the end of a thin stroke seen
// as one turn, the two corners of the flat end are placed where the turn begins and ends.
Corners FindCorners(const Loop& p) {
    Corners result;
    const int n = static_cast<int>(p.size());
    const int lo = Steps(kWideLo), hi = Steps(kWideHi);
    if (n < 2 * hi + 2) return result;
    const Loop ps = SmoothClosed(p, kDetectSigma / kStep, 1);
    const auto raw = Turns(ps, lo, hi);
    std::vector<double> t(n);
    for (int i = 0; i < n; ++i) t[i] = (raw[Mod(i - 1, n)] + 2 * raw[i] + raw[Mod(i + 1, n)]) / 4;
    const int sep = Steps(kCornerSep);
    std::vector<int> peaks;
    for (int i = 0; i < n; ++i) {
        if (t[i] < kWideDeg) continue;
        double best = 0.0;
        for (int k = -sep; k <= sep; ++k) best = std::max(best, t[Mod(i + k, n)]);
        if (t[i] >= best - 1e-9 && (peaks.empty() || i - peaks.back() >= sep)) peaks.push_back(i);
    }
    if (peaks.size() > 1 && peaks.front() + n - peaks.back() < sep) peaks.pop_back();
    const int far0 = Steps(kUturnFarLo), far1 = Steps(kUturnFarHi);
    const bool farKnown = n >= 2 * far1 + 4;
    const auto farTurns = farKnown ? Turns(ps, far0, far1) : std::vector<double>(n, 0.0);
    std::set<int> found;
    for (const int i : peaks) {
        if (!farKnown || (t[i] < kUturnDeg && farTurns[i] < kUturnFarDeg)) {
            found.insert(i);
            result.Strength[i] = t[i];
            continue;
        }
        int pair[2];
        for (int side = 0; side < 2; ++side) {
            const int sign = side == 0 ? -1 : 1;
            // Direction of travel well away from the end.
            const Pt d = (ps[Mod(i + sign * far0, n)] - ps[Mod(i + sign * far1, n)]) * static_cast<double>(-sign);
            int j = i;
            for (int k = 1; k <= far0; ++k) {
                j = Mod(i + sign * k, n);
                if (TurnDegrees(d, ps[Mod(j + 1, n)] - ps[Mod(j - 1, n)]) < 45) break;
            }
            pair[side] = j;
        }
        if (pair[0] != pair[1] && Mod(pair[1] - pair[0], n) >= 2) {
            found.insert(pair[0]); found.insert(pair[1]);
            result.Faces.insert(pair[0]);
            result.Strength[pair[0]] = result.Strength[pair[1]] = 180.0;
        } else {
            found.insert(i);
            result.Strength[i] = t[i];
        }
    }
    result.At.assign(found.begin(), found.end());
    return result;
}

std::vector<Pt> Stretch(const Loop& p, int a, int b) {
    const int n = static_cast<int>(p.size());
    std::vector<Pt> pts(b - a + 1);
    for (int i = a; i <= b; ++i) pts[i - a] = p[Mod(i, n)];
    return pts;
}

// A run that is not a line as a whole may still start or end with a long straight stretch, such
// as a stem running into a bowl. Returns the points where such stretches end.
std::vector<int> StraightEnds(const Loop& p, const std::vector<int>& corners) {
    const int n = static_cast<int>(p.size());
    const int trim = static_cast<int>(RoundHalfEven(kEndTrim / kStep)), need = static_cast<int>(RoundHalfEven(kJointMin / kStep)),
              rest = static_cast<int>(RoundHalfEven(kJointRest / kStep));
    std::vector<int> extra;
    for (std::size_t k = 0; k < corners.size(); ++k) {
        const int a = corners[k], b = k + 1 < corners.size() ? corners[k + 1] : corners[0] + n;
        if (b - a < need + rest + trim) continue;
        auto pts = Stretch(p, a, b);
        const int count = static_cast<int>(pts.size());
        if (FitLine(pts, trim, count - trim).IsLine()) continue;
        for (const bool reversed : {false, true}) {
            if (reversed) std::reverse(pts.begin(), pts.end());
            int best = 0;
            for (int e = trim + need; e < count - rest; e += 2) {
                if (!FitLine(pts, trim, e).IsLine()) break;
                best = e;
            }
            if (best) extra.push_back(reversed ? Mod(b - (best - 1), n) : Mod(a + best - 1, n));
        }
    }
    return extra;
}

enum class RunKind { Curve, Line, Face };

struct Run {
    std::vector<Pt> Points;
    RunKind Kind = RunKind::Curve;
    Line Straight;                 // valid unless Kind is Curve
    int First = 0, Last = 0;       // outline points of its two corners
    double Length = 0.0;
    std::vector<Pt> Drawn;         // the run as drawn: two corners for a line, the curve otherwise
    bool HasLine() const { return Kind != RunKind::Curve; }
};

// The flat end of a stroke: a straight cut square across the stroke. `in` and `out` are the
// outline's unit directions of travel along the stroke's two sides, toward and away from the end.
// A cut within kFaceAxisDeg of horizontal or vertical is made exactly so and sits at the end's
// furthest extent; an oblique cut is placed so that the stroke keeps the area its rounded end had.
Line FaceLine(const std::vector<Pt>& pts, Pt in, Pt out) {
    Pt normal = in - out;   // along the stroke, pointing out of its end
    double length = Length(normal);
    if (length < 1e-9) {
        const Pt chord = pts.back() - pts.front();
        normal = {chord.y, -chord.x};
        length = std::max(Length(normal), 1e-9);
    }
    normal = normal * (1.0 / length);
    double angle = std::fmod(std::atan2(normal.y, normal.x) * (180.0 / kPi), 180.0);
    if (angle < 0) angle += 180.0;
    Line line;
    if (std::min(angle, 180.0 - angle) < kFaceAxisDeg) { line.Snapped = Axis::Vertical; normal = {SignOrOne(normal.x), 0.0}; }
    else if (std::fabs(angle - 90.0) < kFaceAxisDeg) { line.Snapped = Axis::Horizontal; normal = {0.0, SignOrOne(normal.y)}; }
    Pt d{-normal.y, normal.x};
    if (Dot(pts.back() - pts.front(), d) < 0) d = d * -1.0;
    line.Direction = d;
    if (line.Snapped != Axis::None) {
        double furthest = Dot(pts[0], normal);
        for (const Pt& point : pts) furthest = std::max(furthest, Dot(point, normal));
        line.Point = normal * furthest;
        return line;
    }
    const double floor = std::min(Dot(pts.front(), normal), Dot(pts.back(), normal));
    const double width = std::fabs(Dot(pts.back(), d) - Dot(pts.front(), d));
    double area = 0.0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i)
        area += 0.5 * ((Dot(pts[i + 1], normal) - floor) + (Dot(pts[i], normal) - floor)) * (Dot(pts[i + 1], d) - Dot(pts[i], d));
    line.Point = normal * (floor + std::fabs(area) / std::max(width, 1e-9));
    return line;
}

// Source coverage at a point, bilinear between pixel centres.
double InkAt(const Grid& coverage, double x, double y) {
    const double fx = x - 0.5, fy = y - 0.5;
    const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
    const double tx = fx - x0, ty = fy - y0;
    const auto at = [&](int yy, int xx) {
        return (yy < 0 || xx < 0 || yy >= kCells || xx >= kCells) ? 0.0 : coverage[yy * kCells + xx];
    };
    return (at(y0, x0) * (1 - tx) + at(y0, x0 + 1) * tx) * (1 - ty) + (at(y0 + 1, x0) * (1 - tx) + at(y0 + 1, x0 + 1) * tx) * ty;
}

// The stretches between consecutive corners, each classified as stroke end, line or curve.
std::vector<Run> Runs(const Loop& p, const std::vector<int>& corners, const std::set<int>& faces,
                      const std::map<int, double>& strength, const std::set<int>& banned, const Grid& coverage) {
    const int n = static_cast<int>(p.size());
    const int lo = Steps(kWideLo), hi = Steps(kWideHi);
    const auto turns = SignedTurns(p);
    const double sense = Sign(SumAround(turns, 0, n - 1));
    std::vector<Run> runs;
    for (std::size_t k = 0; k < corners.size(); ++k) {
        const int a = corners[k], b = k + 1 < corners.size() ? corners[k + 1] : corners[0] + n;
        Run run;
        run.Points = Stretch(p, a, b);
        run.First = Mod(a, n);
        run.Last = Mod(b, n);
        const int count = static_cast<int>(run.Points.size());
        int trim = static_cast<int>(RoundHalfEven(kEndTrim / kStep));
        while (trim > 0 && count < 2 * trim + 3) --trim;
        for (int i = 0; i + 1 < count; ++i) run.Length += Length(run.Points[i + 1] - run.Points[i]);
        const double chord = Length(run.Points.back() - run.Points.front());
        const bool isBanned = banned.count(run.First) != 0;
        bool face = faces.count(run.First) != 0;
        Pt in = p[Mod(a - lo, n)] - p[Mod(a - hi, n)], out = p[Mod(b + hi, n)] - p[Mod(b + lo, n)];
        in = in * (1.0 / std::max(Length(in), 1e-9));
        out = out * (1.0 / std::max(Length(out), 1e-9));
        // Two corners a stroke's width apart with the outline running back the way it came are the
        // end of a stroke, even when the stroke is curved.
        if (!face && count >= 3 && kFaceMin <= chord && chord <= kFaceMax && run.Length <= kFacePath * chord &&
            n > 2 * hi + count)
            face = TurnDegrees(in, out) >= kFaceTurn;
        if (face && chord > 1e-9) {
            // Both corners must turn the way the outline turns: a pocket between two strokes, or
            // the underside of a stroke's tip, turns the other way at one of them. There must
            // also be ink behind the end for a stroke's length: the outside of a tight bowl turns
            // back on itself too, but has its counter behind it.
            const Pt along = (run.Points.back() - run.Points.front()) * (1.0 / chord);
            const Pt back = (run.Points.front() + run.Points.back()) * 0.5 - Pt{along.y, -along.x} * kFaceDepth;
            face = SumAround(turns, a - lo, a + lo) * sense > 0 && SumAround(turns, b - lo, b + lo) * sense > 0 &&
                   InkAt(coverage, back.x, back.y) >= 0.5;
        }
        if (face && !isBanned && count >= 3) {
            run.Straight = FaceLine(run.Points, in, out);
            run.Kind = RunKind::Face;
        } else if (count - 2 * trim >= 2 && run.Length >= kLineMin && !isBanned) {
            const auto fit = FitLine(run.Points, trim, count - trim);
            if (fit.IsLine() && (fit.Fitted.Snapped != Axis::None || run.Length >= kDiagMin)) {
                run.Straight = fit.Fitted;
                run.Kind = RunKind::Line;
            }
        }
        runs.push_back(std::move(run));
    }
    // A short straight-looking stretch on a round stroke is the flat that the pixel grid leaves
    // there, not a line. A line shorter than kLineLong needs a real corner at one end: one that
    // turns by kLineCornerDeg or more or, for a horizontal or vertical line, the corner of a
    // stroke end.
    std::set<int> faceEnds;
    for (const auto& run : runs)
        if (run.Kind == RunKind::Face) { faceEnds.insert(run.First); faceEnds.insert(run.Last); }
    const auto turnAt = [&](int corner) {
        const auto found = strength.find(corner);
        return found == strength.end() ? 0.0 : found->second;
    };
    for (auto& run : runs) {
        if (run.Kind != RunKind::Line || run.Length >= kLineLong) continue;
        bool real = turnAt(run.First) >= kLineCornerDeg || turnAt(run.Last) >= kLineCornerDeg;
        if (!real && run.Straight.Snapped != Axis::None) real = faceEnds.count(run.First) || faceEnds.count(run.Last);
        if (!real) run.Kind = RunKind::Curve;
    }
    return runs;
}

bool Intersect(const Line& a, const Line& b, Pt* out) {
    const double den = a.Direction.x * b.Direction.y - a.Direction.y * b.Direction.x;
    if (std::fabs(den) < 0.26) return false;   // under 15 degrees apart: no stable intersection
    const Pt w = b.Point - a.Point;
    *out = a.Point + a.Direction * ((w.x * b.Direction.y - w.y * b.Direction.x) / den);
    return true;
}

// One closed outline redrawn as stroke ends, lines and curves. `runs` receives the classified
// runs, empty when the outline has no corner.
Loop Structure(const Loop& p, const std::set<int>& banned, const Grid& coverage, std::vector<Run>* runs) {
    const auto found = FindCorners(p);
    std::vector<int> corners = found.At;
    std::set<int> joints;
    if (!corners.empty()) {
        std::set<int> all(corners.begin(), corners.end());
        for (const int joint : StraightEnds(p, corners))
            if (all.insert(joint).second) joints.insert(joint);
        corners.assign(all.begin(), all.end());
    }
    std::set<int> strong;
    for (const int corner : corners) {
        const auto strength = found.Strength.find(corner);
        if (strength != found.Strength.end() && strength->second >= kStrongDeg && !found.Faces.count(corner)) strong.insert(corner);
    }
    runs->clear();
    for (int round = 0; round < 3 && !corners.empty(); ++round) {
        *runs = Runs(p, corners, found.Faces, found.Strength, banned, coverage);
        const int count = static_cast<int>(runs->size());
        std::set<int> faceEnds;
        for (const auto& run : *runs)
            if (run.Kind == RunKind::Face) { faceEnds.insert(run.First); faceEnds.insert(run.Last); }
        // A weak corner with curve on both sides is no corner: the curve runs through it.
        std::vector<int> keep;
        for (int i = 0; i < count; ++i)
            if (strong.count(corners[i]) || faceEnds.count(corners[i]) || (*runs)[i].HasLine() ||
                (*runs)[Mod(i - 1, count)].HasLine())
                keep.push_back(corners[i]);
        if (keep.size() == corners.size()) break;
        corners = std::move(keep);
    }
    if (!corners.empty() && runs->size() != corners.size())
        *runs = Runs(p, corners, found.Faces, found.Strength, banned, coverage);
    if (corners.empty()) {
        runs->clear();
        return FitClosed(p);
    }
    const int count = static_cast<int>(runs->size());
    std::vector<Pt> corner(count);
    for (int i = 0; i < count; ++i) {   // corner i joins the run ending there and run i, which starts there
        const Pt old = p[corners[i]];
        const Run& before = (*runs)[Mod(i - 1, count)];
        const Run& after = (*runs)[i];
        const bool atFace = after.Kind == RunKind::Face || before.Kind == RunKind::Face;
        const double reach = atFace ? kFaceReach : kCornerReach;
        Pt moved = old;
        if (before.HasLine() && after.HasLine()) {
            Pt meet;
            const bool meets = Intersect(before.Straight, after.Straight, &meet);
            if (meets && Length(meet - old) <= reach) {
                moved = meet;
            } else if (atFace) {
                // The two do not meet near the corner: the stroke end stays flat and the other
                // line ends on it.
                const Line& line = before.Kind == RunKind::Face ? before.Straight : after.Straight;
                moved = line.Point + line.Direction * Dot(old - line.Point, line.Direction);
            } else if (meets) {
                moved = meet;
            }
        } else if (before.HasLine() || after.HasLine()) {
            const Line& line = before.HasLine() ? before.Straight : after.Straight;
            moved = line.Point + line.Direction * Dot(old - line.Point, line.Direction);
        }
        if (banned.count(after.First) && banned.count(before.First)) moved = old;
        const Pt shift = moved - old;
        const double distance = Length(shift);
        if (distance > reach) moved = old + shift * (reach / distance);
        corner[i] = moved;
    }
    Loop out;
    for (int i = 0; i < count; ++i) {
        Run& run = (*runs)[i];
        const Pt c0 = corner[i], c1 = corner[Mod(i + 1, count)];
        if (run.HasLine()) {
            run.Drawn = {c0, c1};
            out.push_back(c0);   // a line needs only its first corner
            continue;
        }
        // The corner moves are carried into the curve, fading along its length.
        auto pts = run.Points;
        const int size = static_cast<int>(pts.size());
        const Pt startShift = c0 - pts.front(), endShift = c1 - pts.back();
        for (int j = 0; j < size; ++j) {
            const double f = j == size - 1 ? 1.0 : j * (1.0 / (size - 1));
            pts[j] = pts[j] + startShift * ((1 - f) * (1 - f)) + endShift * (f * f);
        }
        pts.front() = c0;
        pts.back() = c1;
        // Where the curve meets a line at a joint, which is not a corner, it continues in the
        // line's direction.
        const Run& previous = (*runs)[Mod(i - 1, count)];
        const Run& next = (*runs)[Mod(i + 1, count)];
        const Pt* startTangent = previous.Kind == RunKind::Line && joints.count(run.First) ? &previous.Straight.Direction : nullptr;
        const Pt* endTangent = next.Kind == RunKind::Line && joints.count(run.Last) ? &next.Straight.Direction : nullptr;
        pts = FitOpen(pts, startTangent, endTangent);
        run.Drawn = pts;
        out.insert(out.end(), pts.begin(), pts.end() - 1);
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Fill

// Even-odd fill of closed outlines on a square grid of `size` pixels, `scale` pixels per source
// pixel. Each pixel row is sampled on kScanLines scan lines; along a scan line the ends of each
// span are placed exactly, so edges are neither widened nor narrowed.
std::vector<double> Fill(const std::vector<Loop>& loops, int size, int scale) {
    std::vector<double> out(static_cast<std::size_t>(size) * size, 0.0);
    struct Edge {
        double X0, Y0, Low, High, Slope;
    };
    std::vector<Edge> edges;
    double top = 1e300, bottom = -1e300;
    for (const auto& loop : loops) {
        if (loop.size() < 3) continue;
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const Pt a = loop[i] * static_cast<double>(scale), b = loop[(i + 1) % loop.size()] * static_cast<double>(scale);
            if (a.y == b.y) continue;
            edges.push_back({a.x, a.y, std::min(a.y, b.y), std::max(a.y, b.y), (b.x - a.x) / (b.y - a.y)});
            top = std::min(top, edges.back().Low);
            bottom = std::max(bottom, edges.back().High);
        }
    }
    if (edges.empty()) return out;
    const int first = std::max(0, static_cast<int>(std::floor(top * kScanLines)) - 1);
    const int last = std::min(size * kScanLines, static_cast<int>(std::ceil(bottom * kScanLines)) + 1);
    const double weight = 1.0 / kScanLines;
    // Each edge is entered on the scan lines it crosses.
    std::vector<std::vector<double>> crossings(last > first ? last - first : 0);
    for (const auto& edge : edges) {
        const int from = std::max(first, static_cast<int>(std::floor(edge.Low * kScanLines - 0.5)));
        const int to = std::min(last - 1, static_cast<int>(std::ceil(edge.High * kScanLines - 0.5)));
        for (int line = from; line <= to; ++line) {
            const double y = (line + 0.5) / kScanLines;
            if (edge.Low <= y && y < edge.High) crossings[line - first].push_back(edge.X0 + (y - edge.Y0) * edge.Slope);
        }
    }
    for (int line = first; line < last; ++line) {
        auto& xs = crossings[line - first];
        if (xs.empty()) continue;
        std::sort(xs.begin(), xs.end());
        double* row = &out[static_cast<std::size_t>(line / kScanLines) * size];
        for (std::size_t k = 0; k + 1 < xs.size(); k += 2) {
            const double xa = std::min(std::max(xs[k], 0.0), static_cast<double>(size));
            const double xb = std::min(std::max(xs[k + 1], 0.0), static_cast<double>(size));
            if (xb <= xa) continue;
            const int ia = static_cast<int>(xa), ib = static_cast<int>(xb);
            if (ia == ib) { row[ia] += (xb - xa) * weight; continue; }
            row[ia] += (ia + 1 - xa) * weight;
            for (int x = ia + 1; x < ib; ++x) row[x] += weight;
            if (ib < size) row[ib] += (xb - ib) * weight;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// 6. Outlines of one glyph

double SegmentDistance(Pt c, Pt a, Pt b) {
    const Pt ab = b - a;
    const double t = std::min(1.0, std::max(0.0, Dot(c - a, ab) / std::max(Dot(ab, ab), 1e-12)));
    return Length(a + ab * t - c);
}

double SignedArea(const Loop& loop) {
    double sum = 0.0;
    for (std::size_t i = 0; i < loop.size(); ++i) {
        const Pt a = loop[i], b = loop[(i + 1) % loop.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

std::vector<Loop> GlyphOutlines(const Grid& coverage) {
    auto field = EdgeField(coverage);
    SmoothField(field.Samples, coverage, field.Locked);
    Blur(field.Samples, kField, kContourBlur);
    std::vector<Loop> start;
    for (const auto& contour : Contours(field.Samples, kField)) {
        Loop scaled(contour.size());
        for (std::size_t i = 0; i < contour.size(); ++i) scaled[i] = {(contour[i].x + 0.5) / kSub, (contour[i].y + 0.5) / kSub};
        auto loop = Resample(scaled, kStep);
        if (loop.size() >= 6 && std::fabs(SignedArea(loop)) >= kSpeckArea) start.push_back(std::move(loop));
    }
    std::vector<Loop> loops = start;
    for (std::size_t index = 0; index < start.size(); ++index) {
        // Safety net: with this loop drawn, no source pixel may be further from its coverage than
        // it was by more than kMaxCellChange. Where one is, the two runs nearest that pixel are
        // returned to curves with their corners left where they were found. After a few rounds
        // the loop keeps its start outline. Bridged dents are intended, so the pixels they fill
        // are judged against the bridged outline.
        const auto current = Fill(loops, kCells, 1);
        const Loop bridged = FillDents(start[index]);
        auto candidate = loops;
        candidate[index] = bridged;
        auto wanted = Fill(candidate, kCells, 1);
        std::vector<double> before(wanted.size());
        for (std::size_t i = 0; i < wanted.size(); ++i) {
            wanted[i] = coverage[i] + (wanted[i] - current[i]);
            before[i] = std::fabs(current[i] - coverage[i]);
        }
        std::set<int> banned;
        Loop drawn;
        double worst = 0.0;
        for (int attempt = 0; attempt <= kRepairRounds; ++attempt) {
            std::vector<Run> runs;
            drawn = Structure(bridged, banned, coverage, &runs);
            candidate[index] = drawn;
            const auto after = Fill(candidate, kCells, 1);
            worst = -1e300;
            std::vector<int> bad;
            for (int i = 0; i < kCells * kCells; ++i) {
                const double worse = std::fabs(after[i] - wanted[i]) - before[i];
                worst = std::max(worst, worse);
                if (worse > kMaxCellChange) bad.push_back(i);
            }
            if (bad.empty() || runs.empty()) break;
            const std::size_t bannedBefore = banned.size();
            for (const int cell : bad) {
                const Pt centre{cell % kCells + 0.5, cell / kCells + 0.5};
                std::vector<std::pair<double, int>> distance;
                for (std::size_t r = 0; r < runs.size(); ++r) {
                    double d = 1e300;
                    if (runs[r].HasLine()) d = SegmentDistance(centre, runs[r].Drawn[0], runs[r].Drawn[1]);
                    else for (const Pt& point : runs[r].Drawn) d = std::min(d, Length(point - centre));
                    distance.emplace_back(d, static_cast<int>(r));
                }
                std::stable_sort(distance.begin(), distance.end(),
                                 [](const auto& a, const auto& b) { return a.first < b.first; });
                for (std::size_t r = 0; r < distance.size() && r < 2; ++r) banned.insert(runs[distance[r].second].First);
            }
            if (banned.size() == bannedBefore) break;
        }
        if (worst <= kMaxCellChange) loops[index] = std::move(drawn);
    }
    return loops;
}

// ---------------------------------------------------------------------------------------------
// Levelling on the font's lines

bool Inside(Pt point, const Loop& loop) {
    int crossings = 0;
    for (std::size_t i = 0; i < loop.size(); ++i) {
        const Pt a = loop[i], b = loop[(i + 1) % loop.size()];
        if ((a.y > point.y) != (b.y > point.y) && point.x < a.x + (point.y - a.y) * (b.x - a.x) / (b.y - a.y)) ++crossings;
    }
    return crossings % 2 != 0;
}

// A glyph's loops grouped into shapes: each outer outline with the holes inside it. A letter and
// its accent are two shapes.
std::vector<std::vector<int>> Shapes(const std::vector<Loop>& loops) {
    std::vector<std::vector<int>> groups;
    if (loops.empty()) return groups;
    std::vector<double> areas(loops.size());
    std::size_t largest = 0;
    for (std::size_t i = 0; i < loops.size(); ++i) {
        areas[i] = SignedArea(loops[i]);
        if (std::fabs(areas[i]) > std::fabs(areas[largest])) largest = i;
    }
    const double sign = Sign(areas[largest]);
    std::vector<int> outer, groupOf(loops.size(), -1);
    for (std::size_t i = 0; i < loops.size(); ++i)
        if (Sign(areas[i]) == sign) {
            groupOf[i] = static_cast<int>(groups.size());
            outer.push_back(static_cast<int>(i));
            groups.push_back({static_cast<int>(i)});
        }
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (groupOf[i] >= 0) continue;
        int home = -1;
        for (const int o : outer)
            if (Inside(loops[i][0], loops[o]) && (home < 0 || std::fabs(areas[o]) < std::fabs(areas[home]))) home = o;
        if (home >= 0) groups[groupOf[home]].push_back(static_cast<int>(i));
    }
    return groups;
}

std::pair<double, double> Extent(const std::vector<Loop>& loops, const std::vector<int>& shape) {
    double top = 1e300, bottom = -1e300;
    for (const int i : shape)
        for (const Pt& point : loops[i]) { top = std::min(top, point.y); bottom = std::max(bottom, point.y); }
    return {top, bottom};
}

struct FontLine {
    double At = 0.0;
    int Members = 0;
};

// The font's own horizontal lines (baseline, x-height, cap height and the overshoot of round
// letters), found from the tops or the bottoms of all its shapes: a value that at least
// kLineMembers shapes share within kLineGap is a line, at their median. A line close to a much
// more popular one is that line slightly missed, and is dropped.
std::vector<FontLine> FontLines(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    std::vector<FontLine> found;
    while (!values.empty()) {
        double best = values[0];
        int bestCount = 0;
        for (const double centre : values) {
            int count = 0;
            for (const double v : values) count += std::fabs(v - centre) <= kLineGap;
            if (count > bestCount) { bestCount = count; best = centre; }
        }
        std::vector<double> members, rest;
        for (const double v : values) (std::fabs(v - best) <= kLineGap ? members : rest).push_back(v);
        if (static_cast<int>(members.size()) < kLineMembers) break;
        const std::size_t half = members.size() / 2;
        const double median = members.size() % 2 ? members[half] : (members[half - 1] + members[half]) / 2;
        found.push_back({median, static_cast<int>(members.size())});
        values = std::move(rest);
    }
    std::vector<FontLine> kept;
    for (const auto& line : found) {
        bool dominated = false;
        for (const auto& other : found)
            dominated = dominated || (std::fabs(line.At - other.At) <= kLineMerge && other.Members >= kLineDominance * line.Members);
        if (!dominated) kept.push_back(line);
    }
    std::sort(kept.begin(), kept.end(), [](const FontLine& a, const FontLine& b) { return a.At < b.At; });
    return kept;
}

// The line a top or bottom belongs on: the one it already touches, else the most popular line
// within kSnapReach, else where it is.
double LineFor(double value, const std::vector<FontLine>& lines) {
    double on = value, onDistance = 1e300;
    for (const auto& line : lines)
        if (std::fabs(line.At - value) <= kLineGap && std::fabs(line.At - value) < onDistance) {
            on = line.At;
            onDistance = std::fabs(line.At - value);
        }
    if (onDistance < 1e300) return on;
    const FontLine* best = nullptr;
    for (const auto& line : lines) {
        if (std::fabs(line.At - value) > kSnapReach) continue;
        if (!best || line.Members > best->Members ||
            (line.Members == best->Members && (std::fabs(line.At - value) < std::fabs(best->At - value) ||
                                               (std::fabs(line.At - value) == std::fabs(best->At - value) && line.At > best->At))))
            best = &line;
    }
    return best ? best->At : value;
}

// Each shape of a glyph is stretched vertically so that its top and bottom sit exactly on the
// font's lines, provided its height changes by no more than kSnapStretch. Shapes that share a
// line then stand level.
void Level(std::vector<Loop>& loops, const std::vector<FontLine>& tops, const std::vector<FontLine>& bottoms) {
    for (const auto& shape : Shapes(loops)) {
        const auto [top, bottom] = Extent(loops, shape);
        const double newTop = LineFor(top, tops), newBottom = LineFor(bottom, bottoms);
        if (bottom - top < 1e-6 || newBottom - newTop < 1e-6 ||
            std::fabs((newBottom - newTop) / (bottom - top) - 1) > kSnapStretch)
            continue;
        const double factor = (newBottom - newTop) / (bottom - top);
        for (const int i : shape)
            for (Pt& point : loops[i]) point.y = newTop + (point.y - top) * factor;
    }
}

std::uint32_t U16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return bytes[offset] | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8U);
}

} // namespace

std::vector<std::uint8_t> UpscaleQbfFont(std::span<const std::uint8_t> native, std::uint32_t cell, std::string* error) {
    const auto fail = [&](const char* message) {
        if (error) *error = message;
        return std::vector<std::uint8_t>{};
    };
    if (native.size() < 16 || !std::equal(native.begin(), native.begin() + 4, "QBF1") || native[12] != 4 ||
        native[13] != 16 || native[14] != 16 || native[15] != 2)
        return fail("not a QBF font with 16 x 16 cells of 4-bit coverage");
    if (cell < 16 || cell > 240 || cell % 16) return fail("the output cell must be a multiple of 16, at most 240");
    const std::uint32_t characters = U16(native, 4), glyphs = U16(native, 6);
    const std::size_t directory = 16 + static_cast<std::size_t>(characters) * 8;
    if (!characters || !glyphs || directory + static_cast<std::size_t>(glyphs) * 128 != native.size())
        return fail("QBF directory and glyph table do not fill the file");
    std::vector<bool> used(glyphs, false);
    for (std::uint32_t i = 0; i < characters; ++i) {
        const auto glyph = U16(native, 16 + i * 8 + 2);
        if (glyph >= glyphs) return fail("QBF character refers to an absent glyph");
        used[glyph] = true;
    }
    const int scale = static_cast<int>(cell / 16);
    const auto source = [&](std::uint32_t glyph, int y, int x) -> std::uint8_t {
        const auto byte = native[directory + static_cast<std::size_t>(glyph) * 128 + (y * 16 + x) / 2];
        return (x & 1) ? (byte & 15U) : (byte >> 4U);
    };
    // A cell that no character uses, or that is one flat value, is copied enlarged.
    std::vector<bool> draw(glyphs, false);
    for (std::uint32_t glyph = 0; glyph < glyphs; ++glyph) {
        bool flat = true;
        for (int i = 1; i < 256 && flat; ++i) flat = source(glyph, i / 16, i % 16) == source(glyph, 0, 0);
        draw[glyph] = used[glyph] && !flat;
    }
    std::vector<std::vector<Loop>> outlines(glyphs);
    {
        std::atomic<std::uint32_t> next{0};
        const auto work = [&] {
            for (std::uint32_t glyph = next++; glyph < glyphs; glyph = next++) {
                if (!draw[glyph]) continue;
                Grid coverage{};
                for (int y = 0; y < 16; ++y)
                    for (int x = 0; x < 16; ++x) coverage[(y + kPad) * kCells + x + kPad] = source(glyph, y, x) / 15.0;
                outlines[glyph] = GlyphOutlines(coverage);
            }
        };
        const unsigned threads = std::min(4U, std::max(1U, std::thread::hardware_concurrency()));
        std::vector<std::thread> pool;
        for (unsigned i = 1; i < threads; ++i) pool.emplace_back(work);
        work();
        for (auto& thread : pool) thread.join();
    }
    std::vector<double> tops, bottoms;
    for (std::uint32_t glyph = 0; glyph < glyphs; ++glyph)
        for (const auto& shape : Shapes(outlines[glyph])) {
            const auto [top, bottom] = Extent(outlines[glyph], shape);
            tops.push_back(top);
            bottoms.push_back(bottom);
        }
    const auto topLines = FontLines(tops), bottomLines = FontLines(bottoms);

    std::vector<std::uint8_t> out(native.begin(), native.begin() + directory);
    out[13] = out[14] = static_cast<std::uint8_t>(cell);
    const std::size_t glyphBytes = static_cast<std::size_t>(cell) * cell / 2;
    out.resize(directory + glyphs * glyphBytes, 0);
    const int size = kCells * scale;
    for (std::uint32_t glyph = 0; glyph < glyphs; ++glyph) {
        std::vector<double> filled;
        if (draw[glyph] && !outlines[glyph].empty()) {
            Level(outlines[glyph], topLines, bottomLines);
            filled = Fill(outlines[glyph], size, scale);
        }
        for (std::uint32_t y = 0; y < cell; ++y)
            for (std::uint32_t x = 0; x < cell; ++x) {
                std::uint8_t level;
                if (!draw[glyph]) level = source(glyph, y / scale, x / scale);
                else if (filled.empty()) level = 0;
                else level = static_cast<std::uint8_t>(std::min(15.0, std::max(0.0, std::floor(
                         filled[static_cast<std::size_t>(y + kPad * scale) * size + x + kPad * scale] * 15 + 0.5))));
                auto& byte = out[directory + glyph * glyphBytes + (y * cell + x) / 2];
                byte = (x & 1U) ? static_cast<std::uint8_t>(byte | level) : static_cast<std::uint8_t>(level << 4U);
            }
    }
    if (error) error->clear();
    return out;
}

} // namespace Oot3dNativeGame
