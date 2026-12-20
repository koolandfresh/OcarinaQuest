#pragma once
// VR: what of an area's static geometry can be seen from where the player stands - a "visible from zone" table.
//
// Shared by the areas that use it (the joined Market here; any other area may bake its own table with the same
// code): the area's floor is cut into square cells; from points over each cell (several eye heights above every
// floor the player can stand on) the geometry is drawn into a small cube of depth pictures on the CPU, and each
// group of triangles (a draw: one texture's piece) any of whose triangles is in front of the depth there - with a
// pixel's and a little depth's tolerance - is marked seen, with the box of what was seen of it. A cell's table is
// what its own points and its neighbours' saw (the eye may stand anywhere in the cell, and moves on before a picture
// is drawn), so a group left out from a cell is behind solid geometry from all round it.
//
// Only solid geometry hides (depth written, not alpha tested, and only from the sides the game draws it from).
// The table is baked once, on a thread of its own, and kept on disk keyed by a hash of everything it was made
// from (triangles, floors, the parameters): an edited model makes a new one. Until it is ready, and wherever the
// eye is in no cell with points, everything is drawn as before.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <atomic>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

namespace Oot3dNativeGame {

struct VrZoneVisInput {
    // Triangles: 9 floats each (three corners), the group each is in, and its flags
    std::vector<float> Corners;
    std::vector<uint16_t> Group;
    std::vector<uint8_t> Flags;   // bit 0: hides what is behind it; bit 1: only from its front (counter-clockwise)
    uint32_t Groups = 0U;
    // The floors the player can stand on: 9 floats a triangle (any whose normal is mostly up)
    std::vector<float> Floors;
    // The grid: cells of Cell units from Origin (x, z), Nx by Nz; the points every Step units
    float Origin[2] = {0.0F, 0.0F};
    float Cell = 200.0F, Step = 100.0F;
    int Nx = 0, Nz = 0;
    std::array<float, 3> Heights{20.0F, 75.0F, 140.0F};   // the eye above a floor
    int Face = 128;                                         // a cube face's pictures, pixels a side
};

struct VrZoneVisTable {
    static constexpr uint32_t kMagic = 0x565A514FU;   // "OQZV"
    static constexpr uint32_t kVersion = 1U;
    uint64_t Source = 0U;
    float Origin[2] = {0.0F, 0.0F};
    float Cell = 0.0F;
    int Nx = 0, Nz = 0;
    uint32_t Groups = 0U;
    std::vector<uint8_t> Known;              // a cell with points (its own or a neighbour's)
    std::vector<uint8_t> Seen;               // cell-major, one byte a group (1: seen)
    std::vector<int16_t> Boxes;              // cell-major, 6 a group: low x y z, high x y z (what was seen of it)

    int CellAt(float x, float z) const {
        const int i = static_cast<int>(std::floor((x - Origin[0]) / Cell)), k = static_cast<int>(std::floor((z - Origin[1]) / Cell));
        if (i < 0 || k < 0 || i >= Nx || k >= Nz) return -1;
        const int cell = k * Nx + i;
        return Known[static_cast<size_t>(cell)] != 0U ? cell : -1;
    }
    bool GroupSeen(int cell, uint32_t group) const { return Seen[static_cast<size_t>(cell) * Groups + group] != 0U; }
    const int16_t *GroupBox(int cell, uint32_t group) const { return &Boxes[(static_cast<size_t>(cell) * Groups + group) * 6U]; }
};

inline uint64_t VrZoneVisHash(const VrZoneVisInput &in) {
    uint64_t h = 0xCBF29CE484222325ULL ^ VrZoneVisTable::kVersion;
    const auto mix = [&h](const void *data, size_t bytes) {
        const auto *b = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < bytes; ++i) h = (h ^ b[i]) * 0x100000001B3ULL;
    };
    mix(in.Corners.data(), in.Corners.size() * 4U), mix(in.Group.data(), in.Group.size() * 2U);
    mix(in.Flags.data(), in.Flags.size()), mix(in.Floors.data(), in.Floors.size() * 4U);
    mix(in.Origin, sizeof(in.Origin)), mix(&in.Cell, 4U), mix(&in.Step, 4U), mix(&in.Nx, 4U), mix(&in.Nz, 4U);
    mix(in.Heights.data(), 12U), mix(&in.Face, 4U), mix(&in.Groups, 4U);
    return h;
}

namespace VrZoneVisDetail {

// One eye's cube of depth pictures (1/distance along the face's axis; 0: nothing)
struct Cube {
    int N = 0;
    std::vector<float> Depth;   // 6 faces
};

// The face's axes: right, up, forward
inline void FaceAxes(int face, float r[3], float u[3], float f[3]) {
    static constexpr float kAxes[6][9] = {
        {0, 0, -1, 0, 1, 0, 1, 0, 0},  {0, 0, 1, 0, 1, 0, -1, 0, 0}, {1, 0, 0, 0, 0, -1, 0, 1, 0},
        {1, 0, 0, 0, 0, 1, 0, -1, 0},  {1, 0, 0, 0, 1, 0, 0, 0, 1},  {-1, 0, 0, 0, 1, 0, 0, 0, -1}};
    for (int k = 0; k < 3; ++k) r[k] = kAxes[face][k], u[k] = kAxes[face][3 + k], f[k] = kAxes[face][6 + k];
}

constexpr float kNear = 2.0F;

// A triangle in the face's view, cut at the near plane: up to 4 corners of (x on the picture, y, 1/z)
inline int Project(const float (*p)[3], const float eye[3], const float r[3], const float u[3], const float f[3], int n,
                   float out[4][3]) {
    float v[3][3];
    int ahead = 0;
    for (int c = 0; c < 3; ++c) {
        const float d[3] = {p[c][0] - eye[0], p[c][1] - eye[1], p[c][2] - eye[2]};
        v[c][0] = d[0] * r[0] + d[1] * r[1] + d[2] * r[2];
        v[c][1] = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
        v[c][2] = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        ahead += v[c][2] > kNear ? 1 : 0;
    }
    if (ahead == 0) return 0;
    // Wholly off one side of the face's view
    bool left = true, right = true, below = true, above = true;
    for (int c = 0; c < 3; ++c)
        left = left && v[c][0] < -v[c][2], right = right && v[c][0] > v[c][2], below = below && v[c][1] < -v[c][2],
        above = above && v[c][1] > v[c][2];
    if (left || right || below || above) return 0;
    float poly[4][3];
    int count = 0;
    for (int c = 0; c < 3; ++c) {
        const float *a = v[c], *b = v[(c + 1) % 3];
        if (a[2] > kNear) std::memcpy(poly[count++], a, 12U);
        if ((a[2] > kNear) != (b[2] > kNear)) {
            const float t = (kNear - a[2]) / (b[2] - a[2]);
            poly[count][0] = a[0] + (b[0] - a[0]) * t, poly[count][1] = a[1] + (b[1] - a[1]) * t, poly[count][2] = kNear;
            ++count;
        }
    }
    const float half = 0.5F * static_cast<float>(n);
    for (int c = 0; c < count; ++c) {
        const float w = 1.0F / poly[c][2];
        out[c][0] = half + poly[c][0] * w * half, out[c][1] = half - poly[c][1] * w * half, out[c][2] = w;
    }
    return count;
}

// Draws (write) or tests (!write: whether any pixel within a pixel of it is not behind the depth there) a projected
// polygon. Tested with a tolerance: 2% of depth and a pixel's reach round its edges.
inline bool Raster(float *depth, int n, const float (*q)[3], int count, bool write) {
    bool any = false;
    for (int t = 1; t + 1 < count; ++t) {
        const float *a = q[0], *b = q[t], *c = q[t + 1];
        const float area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        const float grow = write ? 0.0F : 1.0F;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a[0], b[0], c[0]}) - grow)));
        const int x1 = std::min(n - 1, static_cast<int>(std::ceil(std::max({a[0], b[0], c[0]}) + grow)));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a[1], b[1], c[1]}) - grow)));
        const int y1 = std::min(n - 1, static_cast<int>(std::ceil(std::max({a[1], b[1], c[1]}) + grow)));
        if (x0 > x1 || y0 > y1) continue;
        const float wMax = std::max({a[2], b[2], c[2]}), wMin = std::min({a[2], b[2], c[2]});
        if (std::fabs(area) < 1.0e-6F) {
            if (write) continue;
            // A sliver: its nearest depth over the pixels it lies on
            for (int y = y0; y <= y1 && !any; ++y)
                for (int x = x0; x <= x1 && !any; ++x) any = wMax >= depth[y * n + x] * 0.98F;
            if (any) return true;
            continue;
        }
        const float inv = 1.0F / area;
        // Edge functions; for the test each edge pushed out a pixel (its gradient's length)
        const float e[3][3] = {{b[1] - c[1], c[0] - b[0], b[0] * c[1] - b[1] * c[0]},
                               {c[1] - a[1], a[0] - c[0], c[0] * a[1] - c[1] * a[0]},
                               {a[1] - b[1], b[0] - a[0], a[0] * b[1] - a[1] * b[0]}};
        float slack[3];
        for (int k = 0; k < 3; ++k) slack[k] = write ? 0.0F : std::sqrt(e[k][0] * e[k][0] + e[k][1] * e[k][1]) * 1.0F;
        for (int y = y0; y <= y1; ++y) {
            const float py = static_cast<float>(y) + 0.5F;
            for (int x = x0; x <= x1; ++x) {
                const float px = static_cast<float>(x) + 0.5F;
                float l[3];
                bool inside = true;
                for (int k = 0; k < 3 && inside; ++k) {
                    l[k] = (e[k][0] * px + e[k][1] * py + e[k][2]) * (area > 0.0F ? 1.0F : -1.0F);
                    inside = l[k] >= -slack[k];
                }
                if (!inside) continue;
                const float w = std::clamp((l[0] * a[2] + l[1] * b[2] + l[2] * c[2]) * std::fabs(inv), wMin, wMax);
                float &d = depth[y * n + x];
                if (write) {
                    if (w > d) d = w;
                } else if (w >= d * 0.98F) {
                    return true;
                }
            }
        }
    }
    return any;
}

} // namespace VrZoneVisDetail

// Bakes the table (seconds: run it off the game's threads). Returns false if there is nothing to bake.
inline bool VrZoneVisBake(const VrZoneVisInput &in, VrZoneVisTable &out, size_t *samplesOut = nullptr) {
    using namespace VrZoneVisDetail;
    const size_t triangles = in.Group.size();
    if (triangles == 0U || in.Nx <= 0 || in.Nz <= 0 || in.Groups == 0U || in.Floors.empty()) return false;
    const size_t cells = static_cast<size_t>(in.Nx) * static_cast<size_t>(in.Nz);
    // Each cell's own points' result first
    std::vector<uint8_t> ownKnown(cells, 0U), ownSeen(cells * in.Groups, 0U);
    std::vector<float> ownBox(cells * in.Groups * 6U);
    for (size_t i = 0; i < ownBox.size(); i += 6U)
        for (int k = 0; k < 3; ++k) ownBox[i + static_cast<size_t>(k)] = 3.0e38F, ownBox[i + 3U + static_cast<size_t>(k)] = -3.0e38F;
    const int n = std::max(16, in.Face);
    // Floors' heights under a point
    const auto floorsAt = [&](float x, float z, std::vector<float> &ys) {
        ys.clear();
        for (size_t t = 0; t + 9U <= in.Floors.size(); t += 9U) {
            const float *a = &in.Floors[t], *b = a + 3, *c = a + 6;
            const float d = (b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0]);
            if (std::fabs(d) < 1.0e-4F) continue;
            const float s = ((x - a[0]) * (c[2] - a[2]) - (z - a[2]) * (c[0] - a[0])) / d;
            const float tt = ((b[0] - a[0]) * (z - a[2]) - (b[2] - a[2]) * (x - a[0])) / d;
            if (s < -0.01F || tt < -0.01F || s + tt > 1.01F) continue;
            const float y = a[1] + s * (b[1] - a[1]) + tt * (c[1] - a[1]);
            if (std::none_of(ys.begin(), ys.end(), [y](float o) { return std::fabs(o - y) < 10.0F; })) ys.push_back(y);
        }
    };
    // The points with a floor under them
    struct Point {
        float X = 0.0F, Z = 0.0F;
        std::vector<float> Floors;
    };
    std::vector<Point> points;
    const int px = static_cast<int>(std::ceil(static_cast<float>(in.Nx) * in.Cell / in.Step));
    const int pz = static_cast<int>(std::ceil(static_cast<float>(in.Nz) * in.Cell / in.Step));
    for (int gz = 0; gz <= pz; ++gz)
        for (int gx = 0; gx <= px; ++gx) {
            Point point;
            point.X = in.Origin[0] + static_cast<float>(gx) * in.Step, point.Z = in.Origin[1] + static_cast<float>(gz) * in.Step;
            floorsAt(point.X, point.Z, point.Floors);
            if (!point.Floors.empty()) points.push_back(std::move(point));
        }
    std::atomic<size_t> next{0U}, samples{0U};
    std::mutex merge;
    const auto work = [&] {
        std::vector<float> depth(static_cast<size_t>(n) * static_cast<size_t>(n));
        std::vector<uint8_t> triSeen(triangles);
        for (size_t at = next++; at < points.size(); at = next++) {
            const Point &point = points[at];
            std::fill(triSeen.begin(), triSeen.end(), uint8_t{0});
            for (const float floorY : point.Floors)
                for (const float height : in.Heights) {
                    const float eye[3] = {point.X, floorY + height, point.Z};
                    ++samples;
                    for (int face = 0; face < 6; ++face) {
                        float r[3], u[3], f[3];
                        FaceAxes(face, r, u, f);
                        std::fill(depth.begin(), depth.end(), 0.0F);
                        float q[4][3];
                        for (size_t t = 0; t < triangles; ++t) {
                            if ((in.Flags[t] & 1U) == 0U) continue;
                            const float(*p)[3] = reinterpret_cast<const float(*)[3]>(&in.Corners[t * 9U]);
                            if ((in.Flags[t] & 2U) != 0U) {   // Hides only from its front
                                const float e1[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
                                const float e2[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
                                const float nn[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                                if (nn[0] * (eye[0] - p[0][0]) + nn[1] * (eye[1] - p[0][1]) + nn[2] * (eye[2] - p[0][2]) <= 0.0F) continue;
                            }
                            const int count = Project(p, eye, r, u, f, n, q);
                            if (count >= 3) Raster(depth.data(), n, q, count, true);
                        }
                        for (size_t t = 0; t < triangles; ++t) {
                            if (triSeen[t] != 0U) continue;
                            const float(*p)[3] = reinterpret_cast<const float(*)[3]>(&in.Corners[t * 9U]);
                            const int count = Project(p, eye, r, u, f, n, q);
                            if (count >= 3 && Raster(depth.data(), n, q, count, false)) triSeen[t] = 1U;
                        }
                    }
                }
            // The cells this point is a corner (or the inside) of: up to four
            std::lock_guard<std::mutex> lock(merge);
            for (int dz = -1; dz <= 0; ++dz)
                for (int dx = -1; dx <= 0; ++dx) {
                    const int ci = static_cast<int>(std::floor((point.X - in.Origin[0]) / in.Cell + (dx < 0 ? -0.01F : 0.01F)));
                    const int ck = static_cast<int>(std::floor((point.Z - in.Origin[1]) / in.Cell + (dz < 0 ? -0.01F : 0.01F)));
                    if (ci < 0 || ck < 0 || ci >= in.Nx || ck >= in.Nz) continue;
                    const size_t cell = static_cast<size_t>(ck) * static_cast<size_t>(in.Nx) + static_cast<size_t>(ci);
                    ownKnown[cell] = 1U;
                    for (size_t t = 0; t < triangles; ++t) {
                        if (triSeen[t] == 0U) continue;
                        const size_t g = in.Group[t];
                        ownSeen[cell * in.Groups + g] = 1U;
                        float *box = &ownBox[(cell * in.Groups + g) * 6U];
                        for (int c = 0; c < 3; ++c)
                            for (int k = 0; k < 3; ++k) {
                                const float v = in.Corners[t * 9U + static_cast<size_t>(c * 3 + k)];
                                box[k] = std::min(box[k], v), box[3 + k] = std::max(box[3 + k], v);
                            }
                    }
                }
        }
    };
    // Half the CPU's threads (the game's own keep running), at least one
    const unsigned threads = std::max(1U, std::min(8U, std::thread::hardware_concurrency() / 2U));
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
    work();
    for (auto &thread : pool) thread.join();
    // A cell's table: its own and its eight neighbours' points
    out.Source = VrZoneVisHash(in);
    out.Origin[0] = in.Origin[0], out.Origin[1] = in.Origin[1], out.Cell = in.Cell, out.Nx = in.Nx, out.Nz = in.Nz, out.Groups = in.Groups;
    out.Known.assign(cells, 0U), out.Seen.assign(cells * in.Groups, 0U), out.Boxes.assign(cells * in.Groups * 6U, 0);
    for (int k = 0; k < in.Nz; ++k)
        for (int i = 0; i < in.Nx; ++i) {
            const size_t cell = static_cast<size_t>(k) * static_cast<size_t>(in.Nx) + static_cast<size_t>(i);
            std::vector<float> box(in.Groups * 6U);
            for (uint32_t g = 0; g < in.Groups; ++g)
                for (int a = 0; a < 3; ++a) box[g * 6U + static_cast<uint32_t>(a)] = 3.0e38F, box[g * 6U + 3U + static_cast<uint32_t>(a)] = -3.0e38F;
            bool known = false;
            for (int dk = -1; dk <= 1; ++dk)
                for (int di = -1; di <= 1; ++di) {
                    const int ni = i + di, nk = k + dk;
                    if (ni < 0 || nk < 0 || ni >= in.Nx || nk >= in.Nz) continue;
                    const size_t other = static_cast<size_t>(nk) * static_cast<size_t>(in.Nx) + static_cast<size_t>(ni);
                    if (ownKnown[other] == 0U) continue;
                    known = true;
                    for (uint32_t g = 0; g < in.Groups; ++g) {
                        if (ownSeen[other * in.Groups + g] == 0U) continue;
                        out.Seen[cell * in.Groups + g] = 1U;
                        const float *b = &ownBox[(other * in.Groups + g) * 6U];
                        for (int a = 0; a < 3; ++a)
                            box[g * 6U + static_cast<uint32_t>(a)] = std::min(box[g * 6U + static_cast<uint32_t>(a)], b[a]),
                            box[g * 6U + 3U + static_cast<uint32_t>(a)] = std::max(box[g * 6U + 3U + static_cast<uint32_t>(a)], b[3 + a]);
                    }
                }
            // Only a cell whose own points saw: its neighbours' alone may not reach all of it
            out.Known[cell] = known && ownKnown[cell] != 0U ? 1U : 0U;
            for (uint32_t g = 0; g < in.Groups; ++g)
                for (int a = 0; a < 6; ++a) {
                    const float v = box[g * 6U + static_cast<uint32_t>(a)];
                    // Rounded outwards
                    const float r = a < 3 ? std::floor(v) - 1.0F : std::ceil(v) + 1.0F;
                    out.Boxes[(cell * in.Groups + g) * 6U + static_cast<size_t>(a)] =
                        static_cast<int16_t>(std::clamp(std::fabs(v) < 1.0e30F ? r : 0.0F, -32767.0F, 32767.0F));
                }
        }
    if (samplesOut != nullptr) *samplesOut = samples.load();
    return true;
}

inline bool VrZoneVisSave(const std::string &path, const VrZoneVisTable &t) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    const uint32_t head[2] = {VrZoneVisTable::kMagic, VrZoneVisTable::kVersion};
    file.write(reinterpret_cast<const char *>(head), 8);
    file.write(reinterpret_cast<const char *>(&t.Source), 8);
    file.write(reinterpret_cast<const char *>(t.Origin), 8);
    file.write(reinterpret_cast<const char *>(&t.Cell), 4);
    file.write(reinterpret_cast<const char *>(&t.Nx), 4);
    file.write(reinterpret_cast<const char *>(&t.Nz), 4);
    file.write(reinterpret_cast<const char *>(&t.Groups), 4);
    file.write(reinterpret_cast<const char *>(t.Known.data()), static_cast<std::streamsize>(t.Known.size()));
    file.write(reinterpret_cast<const char *>(t.Seen.data()), static_cast<std::streamsize>(t.Seen.size()));
    file.write(reinterpret_cast<const char *>(t.Boxes.data()), static_cast<std::streamsize>(t.Boxes.size() * 2U));
    return static_cast<bool>(file);
}

// Reads a table kept on disk; false unless it was made from exactly this input
inline bool VrZoneVisLoad(const std::string &path, uint64_t source, VrZoneVisTable &t) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    uint32_t head[2] = {};
    file.read(reinterpret_cast<char *>(head), 8);
    if (!file || head[0] != VrZoneVisTable::kMagic || head[1] != VrZoneVisTable::kVersion) return false;
    file.read(reinterpret_cast<char *>(&t.Source), 8);
    file.read(reinterpret_cast<char *>(t.Origin), 8);
    file.read(reinterpret_cast<char *>(&t.Cell), 4);
    file.read(reinterpret_cast<char *>(&t.Nx), 4);
    file.read(reinterpret_cast<char *>(&t.Nz), 4);
    file.read(reinterpret_cast<char *>(&t.Groups), 4);
    if (!file || t.Source != source || t.Nx <= 0 || t.Nz <= 0 || t.Nx > 4096 || t.Nz > 4096 || t.Groups == 0U || t.Groups > 65535U)
        return false;
    const size_t cells = static_cast<size_t>(t.Nx) * static_cast<size_t>(t.Nz);
    t.Known.resize(cells), t.Seen.resize(cells * t.Groups), t.Boxes.resize(cells * t.Groups * 6U);
    file.read(reinterpret_cast<char *>(t.Known.data()), static_cast<std::streamsize>(t.Known.size()));
    file.read(reinterpret_cast<char *>(t.Seen.data()), static_cast<std::streamsize>(t.Seen.size()));
    file.read(reinterpret_cast<char *>(t.Boxes.data()), static_cast<std::streamsize>(t.Boxes.size() * 2U));
    return static_cast<bool>(file);
}

} // namespace Oot3dNativeGame
