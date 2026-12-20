#pragma once
// Dynamic resolution's judgement: the level (fast/vr/vr_head.h kPictureScales) the eyes' pictures are
// drawn at, from the GPU's time on each picture. Kept apart from the OpenXR code so that it can be run
// on its own (tests/vr_picture_scale_tests.cpp). The method is TimeSplitters 2 VR's, on this game's
// numbers: down is fast, up is slow, and every sample is first turned into what its picture would have cost whole - a level change reaches the measurements some
// pictures later (up to three are in flight), and judging old samples as if drawn at the new level is
// what makes such a loop swing.
//
//   cost(level) = fixed + (1 - fixed) * scale^2
// fixed: the share of a picture's GPU time that does not shrink with it - measured on the Quest 3 in
// Hyrule Field: about 0.5. The scan-out - FXAA in it - is drawn at the whole picture's size whatever
// the level. With a smaller share the judgement takes a level up to be dearer than it is and stays
// down where there is room.
//
//   whole = busy / cost(level the picture was drawn at)
//   now   = whole * cost(current level)
//
// against the budget L, the largest GPU time the picture latch still shows on time
// ((the picture's interval - 2 ms) / 1.2):
//   now > 1.03 L            at once (not within 2 pictures of the last change): down to the level that
//                           brings it under 0.90 L, two levels at most
//   now > 0.96 L twice      down a level
//   whole * cost(level - 1) < 0.84 L for about a second of pictures: up a level; an up that had to be
//                           taken back doubles the wait for the next
// and nothing within 6 pictures of a change, nor while `hold` (a stall).
// During arrival, wait for three consecutive expensive pictures and only move down.
#include "fast/vr/vr_head.h"

#include <algorithm>
#include <cstdint>

namespace Fast::Vr {

class PictureScaleControl {
  public:
    static constexpr float kFixedShare = 0.5F;
    static constexpr uint32_t kCooldownPictures = 6U;
    static constexpr uint32_t kUpAfterPictures = 45U;

    [[nodiscard]] static float Cost(int level, float fixedShare = kFixedShare) noexcept {
        const float scale = kPictureScales[std::clamp(level, 0, kPictureScaleCount - 1)];
        return fixedShare + (1.0F - fixedShare) * scale * scale;
    }
    // The deepest level whose scale is still at least `least` (vr.cfg dynamic_resolution_min)
    [[nodiscard]] static int FloorLevel(float least) noexcept {
        int floor = 0;
        for (int level = 1; level < kPictureScaleCount; ++level)
            if (kPictureScales[level] >= least - 0.001F) floor = level;
        return floor;
    }

    [[nodiscard]] int Level() const noexcept { return mLevel; }
    // A picture's GPU time whole, smoothed (0: none measured yet)
    [[nodiscard]] float WholeMs() const noexcept { return mWholeMs; }
    void Reset() noexcept { *this = PictureScaleControl{}; }

    struct Counts {
        uint32_t Pictures = 0, Downs = 0, AtOnce = 0, Ups = 0;
        float ScaleSum = 0.0F, Least = 1.0F;
    };
    // What happened since the last call: the ten seconds' line
    [[nodiscard]] Counts TakeCounts() noexcept {
        const Counts counts = mCounts;
        mCounts = Counts{};
        return counts;
    }

    // One picture: the GPU's time on it, the level it was drawn at (under 0: not an eyes' picture),
    // the budget, the deepest level allowed.
    void Sample(float busyMs, int drawnLevel, float budgetMs, int floor, bool hold, bool arriving = false) noexcept {
        floor = std::clamp(floor, 0, kPictureScaleCount - 1);
        if (mLevel > floor) Change(floor);
        if (drawnLevel < 0 || !(busyMs > 0.0F) || busyMs >= 100.0F) {
            mArrivalOver = 0U;
            return;
        }
        const float whole = busyMs / Cost(drawnLevel);
        mWholeMs = mWholeMs <= 0.0F ? whole : mWholeMs + (whole - mWholeMs) * 0.1F;
        ++mSinceChange;
        ++mCounts.Pictures;
        mCounts.ScaleSum += kPictureScales[mLevel];
        mCounts.Least = std::min(mCounts.Least, kPictureScales[mLevel]);
        if (mUpToProve && ++mSinceUp > 300U) mUpToProve = false, mUpAfter = kUpAfterPictures;
        if (hold || !(budgetMs > 0.0F)) {
            mArrivalOver = mOver = mRoom = 0U;
            return;
        }
        const float now = whole * Cost(mLevel);
        if (arriving) {
            // Never chase a single load spike, or use a cheap fade to raise the scale.
            mRoom = mOver = 0U;
            if (now <= budgetMs || mLevel >= floor || drawnLevel != mLevel) {
                mArrivalOver = 0U;
                return;
            }
            if (++mArrivalOver < 3U) return;
            if (now <= 1.03F * budgetMs) {
                ++mCounts.Downs;
                Down(mLevel + 1);
                return;
            }
        } else {
            mArrivalOver = 0U;
        }
        if (now > 1.03F * budgetMs && mLevel < floor && mSinceChange >= 2U) {
            int level = mLevel;
            for (int steps = 0; level < floor && steps < 2 && whole * Cost(level) > 0.90F * budgetMs; ++steps) ++level;
            if (level != mLevel) {
                ++mCounts.Downs, ++mCounts.AtOnce;
                Down(level);
                return;
            }
        }
        if (mSinceChange < kCooldownPictures) return;
        if (now > 0.96F * budgetMs) {
            mRoom = 0U;
            if (++mOver >= 2U && mLevel < floor) {
                ++mCounts.Downs;
                Down(mLevel + 1);
            }
            return;
        }
        mOver = 0U;
        if (mLevel > 0 && whole * Cost(mLevel - 1) < 0.84F * budgetMs) {
            if (++mRoom >= mUpAfter) {
                ++mCounts.Ups;
                Change(mLevel - 1);
                mUpToProve = true;
                mSinceUp = 0U;
            }
        } else {
            mRoom = 0U;
        }
    }

  private:
    void Change(int level) noexcept {
        mLevel = level;
        mSinceChange = 0U;
        mArrivalOver = mOver = mRoom = 0U;
    }
    void Down(int level) noexcept {
        // An up that did not hold: wait twice as long for the next (at most 16 times the usual)
        if (mUpToProve && mSinceUp < 90U) mUpAfter = std::min(mUpAfter * 2U, kUpAfterPictures * 16U);
        mUpToProve = false;
        Change(level);
    }

    int mLevel = 0;
    float mWholeMs = 0.0F;
    uint32_t mSinceChange = 1000U, mArrivalOver = 0U, mOver = 0U, mRoom = 0U;
    uint32_t mUpAfter = kUpAfterPictures, mSinceUp = 0U;
    bool mUpToProve = false;
    Counts mCounts;
};

} // namespace Fast::Vr
