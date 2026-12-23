#pragma once
#include "fast/vr/vr_head.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace Fast::Vr {

// Applies only to the static Market replacements. Unknown settings retain the full draw.
inline int MarketClusterMode() {
    static const int mode = [] {
        const char* setting = std::getenv("TRIAEVUM_VR_MARKET_CLUSTERS");
        if (setting && std::strcmp(setting, "check") == 0) return 2;
        return CurrentSettings().MarketCulling ? 1 : 0;
    }();
    return mode;
}

struct MarketClusters {
    struct Box {
        float Low[3], High[3];
    };
    struct Run {
        uint32_t BoxIndex, First, Count;
    };
    using Bytes = std::shared_ptr<const std::vector<uint8_t>>;
    Bytes Positions, Indices;
    std::vector<Box> Boxes;
    std::vector<Run> Runs;

    // A centroid chooses a bin. Every vertex expands its actual bounds, including seams
    // and large crossing triangles. Runs reference the original immutable index order.
    static std::shared_ptr<const MarketClusters> Build(const Bytes& positions, const Bytes& indices) {
        if (!positions || !indices || positions->empty() || positions->size() % 12U ||
            indices->size() % 6U || indices->size() < 600U || indices->size() > 2000000U) return {};
        auto result = std::make_shared<MarketClusters>();
        result->Positions = positions;
        result->Indices = indices;
        std::map<std::pair<int, int>, uint32_t> bins;
        for (uint32_t i = 0; i < indices->size() / 2U; i += 3U) {
            float p[3][3];
            for (uint32_t j = 0; j < 3; ++j) {
                uint16_t index;
                std::memcpy(&index, indices->data() + 2U * (i + j), 2U);
                if (index >= positions->size() / 12U) return {};
                std::memcpy(p[j], positions->data() + 12U * index, 12U);
                for (float coord : p[j])
                    if (!std::isfinite(coord) || std::abs(coord) > 100000.0F) return {};
            }
            const auto cell = [&](int d) {
                return static_cast<int>(std::floor((p[0][d] + p[1][d] + p[2][d]) / 1536.0F));
            };
            auto [it, added] = bins.emplace(std::make_pair(cell(0), cell(2)), static_cast<uint32_t>(bins.size()));
            if (added) result->Boxes.push_back({{100000,100000,100000},{-100000,-100000,-100000}});
            Box& box = result->Boxes[it->second];
            for (auto& point : p) {
                for (int d = 0; d < 3; ++d) {
                    box.Low[d] = std::min(box.Low[d], point[d]);
                    box.High[d] = std::max(box.High[d], point[d]);
                }
            }
            auto& runs = result->Runs;
            if (runs.empty() || runs.back().BoxIndex != it->second) runs.push_back({it->second, i, 0});
            runs.back().Count += 3;
        }
        return result;
    }
};

struct MarketEye {
    float Model[3][4], View[3][4], Projection[4][4];
    float Planes[5][4];
    // Support plane in object space, allowing 12.5% around the whole clip volume.
    // No near/far assumptions, division or dependence on winding and screen orientation.
    bool Prepare() {
        const auto valid = [](const auto& rows) {
            for (const auto& row : rows)
                for (float c : row) if (!std::isfinite(c) || std::abs(c) > 100000.0F) return false;
            return true;
        };
        if (!valid(Model) || !valid(View) || !valid(Projection)) return false;
        for (int i = 0; i < 5; ++i) {
            auto& plane = Planes[i];
            for (int j = 0; j < 4; ++j)
                plane[j] = i == 4 ? Projection[3][j] :
                    1.125F * Projection[3][j] + (i % 2 ? -1.0F : 1.0F) * Projection[i / 2][j];
            for (const auto* rows : {View, Model}) {
                const float x = plane[0], y = plane[1], z = plane[2], w = plane[3];
                for (int j = 0; j < 4; ++j)
                    plane[j] = x * rows[0][j] + y * rows[1][j] + z * rows[2][j] + (j == 3 ? w : 0);
            }
        }
        return valid(Planes);
    }
    bool Outside(const MarketClusters::Box& box) const {
        for (const auto& plane : Planes) {
            float support = plane[3];
            for (int d = 0; d < 3; ++d)
                support += plane[d] * (plane[d] > 0 ? box.High[d] : box.Low[d]);
            if (support < -4.0F) return true;
        }
        return false;
    }

    // Independent check-only oracle: apply each stage separately in double precision,
    // then require a common excluding half-space for all three vertices.
    bool CheckTriangle(const MarketClusters& mesh, uint32_t first) const {
        uint32_t mask = 31U;
        for (uint32_t j = first; j < first + 3U; ++j) {
            uint16_t index;
            std::memcpy(&index, mesh.Indices->data() + 2U * j, 2U);
            float p[3];
            std::memcpy(p, mesh.Positions->data() + 12U * index, 12U);
            double v[4] = {p[0],p[1],p[2],1};
            const auto apply = [&](const auto& rows) {
                const auto x = v[0], y = v[1], z = v[2];
                size_t i = 0;
                for (const auto& r : rows) v[i++] = x * r[0] + y * r[1] + z * r[2] + r[3];
            };
            apply(Model);
            apply(View);
            apply(Projection);
            const double w = v[3];
            mask &= (v[0] < -w ? 1U : 0U) | (v[0] > w ? 2U : 0U) |
                    (v[1] < -w ? 4U : 0U) | (v[1] > w ? 8U : 0U) | (w < 0 ? 16U : 0U);
        }
        return mask != 0U;
    }
};

struct MarketDraw {
    const MarketClusters* Mesh;
    MarketEye Eyes[2];
    uint32_t Filter(uint8_t* output, uint32_t& failures) const {
        static thread_local std::vector<uint8_t> omit;
        omit.resize(Mesh->Boxes.size());
        bool changed = false;
        for (size_t i = 0; i < omit.size(); ++i) {
            const auto& box = Mesh->Boxes[i];
            omit[i] = Eyes[0].Outside(box) && Eyes[1].Outside(box);
            changed |= omit[i] != 0;
        }
        const auto count = static_cast<uint32_t>(Mesh->Indices->size() / 2U);
        if (!changed) return count;
        uint32_t begin = 0, kept = 0;
        const auto copyUntil = [&](uint32_t end) {
            if (output && end > begin)
                std::memcpy(output + kept * 2U, Mesh->Indices->data() + begin * 2U, (end - begin) * 2U);
            kept += end - begin;
        };
        for (const auto& run : Mesh->Runs) {
            if (!omit[run.BoxIndex]) continue;
            copyUntil(run.First);
            begin = run.First + run.Count;
            if (!output) {
                for (uint32_t i = run.First; i < begin; i += 3U)
                    if (!Eyes[0].CheckTriangle(*Mesh, i) || !Eyes[1].CheckTriangle(*Mesh, i)) ++failures;
            }
        }
        copyUntil(count);
        return kept;
    }
};

// Only live for the synchronous title-to-Vulkan call. The backend also requires
// matching immutable index storage and its full count before accepting it.
inline thread_local const MarketDraw* PendingMarketDraw = nullptr;
} // namespace Fast::Vr
