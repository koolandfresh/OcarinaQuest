#pragma once

// Builds the possessed knight's model at run time: the player's soldier is
// fitted to the loaded En_Ik skeleton in memory. No CMB is stored and the
// RomFS is not written. Both input layouts are specific to the EUR title.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace Oot3dA32Window::TrialGuard {
using Bytes = std::span<const uint8_t>;
inline uint32_t Fingerprint(Bytes data) {
    uint32_t h = 2166136261u;
    for (uint8_t v : data) h = (h ^ v) * 16777619u;
    return h;
}
template<class T> T Read(Bytes data, size_t at) {
    T v;
    std::memcpy(&v, data.data() + at, sizeof v);
    return v;
}
template<class T> void Write(std::span<uint8_t> data, size_t at, T v) {
    std::memcpy(data.data() + at, &v, sizeof v);
}

struct Vec {
    double x, y, z;
    Vec operator+(Vec v) const { return {x+v.x, y+v.y, z+v.z}; }
    Vec operator-(Vec v) const { return {x-v.x, y-v.y, z-v.z}; }
    Vec operator*(double s) const { return {x*s, y*s, z*s}; }
    double Dot(Vec v) const { return x*v.x + y*v.y + z*v.z; }
};
struct Bind {
    Vec x, y, z, origin;
    Vec Rotate(Vec v) const { return x*v.x + y*v.y + z*v.z; }
    Vec Inverse(Vec v) const { return {x.Dot(v), y.Dot(v), z.Dot(v)}; }
};
inline Vec Point(Bytes data, size_t at) {
    return {Read<float>(data,at), Read<float>(data,at+4), Read<float>(data,at+8)};
}
template<size_t N> auto Skeleton(Bytes data) {
    std::array<Bind,N> bones;
    for (size_t i = 0; i < N; ++i) {
        const size_t at = 0x54 + 40*i;
        const auto r = Point(data,at+16);
        const auto cx = std::cos(r.x), cy = std::cos(r.y), cz = std::cos(r.z);
        const auto sx = std::sin(r.x), sy = std::sin(r.y), sz = std::sin(r.z);
        Bind local{{cy*cz,cy*sz,-sy}, {cz*sx*sy-cx*sz,cx*cz+sx*sy*sz,cy*sx},
                   {cx*cz*sy+sx*sz,cx*sy*sz-cz*sx,cx*cy}, Point(data,at+28)};
        const int parent = Read<int16_t>(data,at+2);
        if (parent >= 0) {
            const auto &p = bones[parent];
            local = {p.Rotate(local.x), p.Rotate(local.y), p.Rotate(local.z), p.origin+p.Rotate(local.origin)};
        }
        bones[i] = local;
    }
    return bones;
}
inline double Height(double y) {
    constexpr double from[] = {0,635,2169,3321,5100,6000,7600}, to[] = {0,399,1700,3600,5162,5700,7300};
    for (int i = 1; i < 7; ++i)
        if (y <= from[i]) return std::lerp(to[i-1],to[i],(std::max(0.,y)-from[i-1])/(from[i]-from[i-1]));
    return to[6];
}

// Change ETC1A4 base colours only. Preserve the guard's alpha and armour detail.
inline void Tint(std::span<uint8_t> texture) {
    for (int y = 0; y < 128; y += 4) for (int x = 0; x < 128; x += 4) {
        const int tile = (y/8*16+x/8)*4 + y%8/4*2 + x%8/4;
        const int at = 16*tile + 8;
        if (x >= 8 && x < 20 && y == 16) {
            uint64_t slit = 0xAA0000FC00000000ULL;
            for (int i = 0; i < 16; ++i) {
                const int u = x + i/4;
                const double dist = std::abs(i%4 - (2 - (u-8)/8.));
                if (dist > 1 || u == 8 || u == 19) slit |= 0x10001ULL << i;
                else if (dist < .6 && u >= 11 && u <= 15) slit |= 1ULL << i;
            }
            Write(texture, at, slit);
            continue;
        }
        using RGB = std::array<double,3>;
        const auto tint = x < 36 && y < 64 ? RGB{.25,.18,.29} :
                          x >= 40 && x < 84 && y >= 72 && y < 92 ? RGB{.27,.30,.55} : RGB{.85,.81,.98};
        for (int c = 0; c < 3; ++c) {
            auto &v = texture[at+7-c];
            auto scale = [&](int a) { return int(std::nearbyint(a*tint[c])); };
            if (texture[at+4] & 2) {
                const int base = v >> 3, delta = (v & 7) - ((v & 4) ? 8 : 0);
                v = scale(base)*8 + ((scale(base+delta)-scale(base)) & 7);
            } else v = 16*scale(v>>4) + scale(v&15);
        }
    }
}

inline bool Fit(Bytes soldier, std::span<uint8_t> target) {
    if (soldier.size() != 40448 || Fingerprint(soldier) != 0x749c43db ||
        target.size() != 110848 || Fingerprint(target) != 0xe0c8879d) return false;
    const auto src = Skeleton<16>(soldier);
    const auto dst = Skeleton<29>(target);
    constexpr int joints[] = {0,22,23,24,25,26,27,28,3,5,6,7,10,11,12,19};
    std::vector<uint8_t> body(soldier.begin(),soldier.end());
    constexpr size_t sklm = 0x664, shapes = 0x698, vatr = 0xe50, indices = 0x4ae0;
    const auto mesh = sklm + Read<uint32_t>(soldier,sklm+8);
    Write<uint16_t>(body,mesh+14,16);
    for (int i = 0; i < 5; ++i) {
        body[mesh+18+4*i] = i == 0 || i == 3 ? 7 : 2;
        body[mesh+19+4*i] = i < 3 ? 3 : 2;
        const auto sep = shapes + Read<uint16_t>(soldier,shapes+16+2*i);
        auto attr = [&](int slot) {
            return vatr + Read<uint32_t>(soldier,vatr+16+8*slot) + Read<uint32_t>(soldier,sep+36+28*slot);
        };
        std::array<bool,492> seen{};
        for (int j = 0; j < Read<uint16_t>(soldier,sep+8); ++j) {
            const auto prm = sep + Read<uint16_t>(soldier,sep+0x108+j*2);
            const auto palette = prm + Read<uint32_t>(soldier,prm+16);
            const auto draw = prm + Read<uint32_t>(soldier,prm+20);
            for (int k = 0; k < Read<uint16_t>(soldier,prm+14); ++k)
                Write<uint16_t>(body,palette+2*k,joints[Read<uint16_t>(soldier,palette+2*k)]);
            for (int k = 0; k < Read<uint16_t>(soldier,draw+20); ++k) {
                const int ix = Read<uint16_t>(soldier,indices+2*(Read<uint16_t>(soldier,draw+22)+k));
                if (seen[ix]) continue;
                seen[ix] = true;
                const auto pos = attr(0)+12*ix, norm = attr(1)+3*ix;
                Vec p = Point(soldier,pos), n{double(int8_t(soldier[norm])),double(int8_t(soldier[norm+1])),double(int8_t(soldier[norm+2]))};
                Vec q{}, normal{};
                if (i >= 3) {
                    // Shorten the tail and register the point with the spear collider.
                    q = {p.x-510+396,-p.z-70-62,p.y*(p.y < 0 ? 5345./4787 : 2200./3484)};
                    normal = {n.x,-n.z,n.y};
                } else if (i == 2) {
                    q = dst[19].Inverse(src[15].Rotate(p));
                    normal = dst[19].Inverse(src[15].Rotate(n));
                } else for (int lane = 0; lane < 2; ++lane) {
                    const double w = soldier[attr(7)+ix*2+lane]/100.;
                    if (!w) continue;
                    const int bone = Read<uint16_t>(soldier,palette+2*soldier[attr(6)+ix*2+lane]);
                    Vec v = p, dir = n;
                    if (bone >= 9 && bone <= 14) {
                        const auto &a = src[bone], &b = dst[joints[bone]];
                        auto turn = [&](Vec t) { return b.Rotate(bone >= 12 ? Vec{t.x,-t.z,t.y} : Vec{t.x,t.z,-t.y}); };
                        v = a.Inverse(p-a.origin);
                        if (bone != 11 && bone != 14)
                            v.x *= double(Read<float>(target,0x54+40*(joints[bone]+1)+28)) / Read<float>(soldier,0x54+40*(bone+1)+28);
                        v = b.origin + turn(v);
                        dir = turn(a.Inverse(n));
                    } else {
                        v.y = Height(p.y);
                        v.z -= 200*std::clamp((p.y-3400)/2300,0.,1.);
                    }
                    q = q + v*w;
                    normal = normal + dir*w;
                }
                Write(body,pos,std::array<float,3>{float(q.x),float(q.y),float(q.z)});
                normal = normal * (127/std::max(1e-8,std::sqrt(normal.Dot(normal))));
                Write(body,norm,std::array<int8_t,3>{int8_t(std::nearbyint(normal.x)),int8_t(std::nearbyint(normal.y)),int8_t(std::nearbyint(normal.z))});
            }
        }
    }
    constexpr size_t base = 0x199c, tex = 0x10700;
    std::copy(body.begin()+sklm,body.begin()+0x5c00,target.begin()+base);
    Write(target,0x20,Read<uint32_t>(soldier,0x20));
    for (int at : {0x34,0x38,0x3c}) Write<uint32_t>(target,at,base+Read<uint32_t>(soldier,at)-sklm);
    std::copy(soldier.begin()+0x5c00,soldier.end(),target.begin()+tex);
    Tint(target.subspan(tex));
    return true;
}
} // namespace Oot3dA32Window::TrialGuard
