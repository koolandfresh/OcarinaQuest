// Measured ears (oot3d_vr_audio3d_ears.h). Ported from TimeSplitters 2 VR (xboxrecomp/src/hle/audio_hrtf.c,
// audio_ears.h and the measured-ears path of audio_output_sdl.c), the same arithmetic in C++.
#include "oot3d_vr_audio3d_ears.h"

#include "sadie_hrtf/sadie_hrtf_data.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace Oot3dA32Window::Audio3d {

struct HrtfSet {
    uint32_t Rate = 0U;
    std::vector<float> Ir;   // per direction: left kHrtfTaps, right kHrtfTaps
};

namespace {

constexpr uint32_t kMaxRings = 32U;
constexpr uint32_t kMaxRates = 8U;
constexpr int kSincHalf = 16;   // the resampler's reach, input taps each side
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kEarRing = 128U;

std::mutex gLock;
uint32_t gRings = 0U, gFirst[kMaxRings + 1U] = {};   // where each ring starts, in directions
int gState = 0;                                     // 0 not yet, 1 ready, -1 none
HrtfSet gSets[kMaxRates];
uint32_t gSetCount = 0U;

// The table as floats, once (gLock held).
bool Load() {
    if (gState != 0) return gState > 0;
    gState = -1;
    if (!HrtfPresent()) return false;
    gRings = recomp_hrtf_data_rings;
    uint32_t count = 0U;
    for (uint32_t ring = 0; ring < gRings; ++ring) {
        gFirst[ring] = count;
        count += recomp_hrtf_data_ring_count[ring];
    }
    gFirst[gRings] = count;
    gSets[0].Rate = recomp_hrtf_data_rate;
    gSets[0].Ir.resize(static_cast<size_t>(count) * 2U * kHrtfTaps);
    for (size_t index = 0; index < gSets[0].Ir.size(); ++index)
        gSets[0].Ir[index] = static_cast<float>(recomp_hrtf_data[index]) * recomp_hrtf_data_scale;
    gSetCount = 1U;
    gState = 1;
    std::fprintf(stderr, "TRIAEVUM_VR audio3d: measured ears, %u directions in %u rings: %s\n", count, gRings,
                 recomp_hrtf_data_source);
    return true;
}

// One response from the table's rate to another: the band-limited curve through its taps (a Hann-windowed sinc
// cut at the lower Nyquist), sampled at the new rate and scaled so each frequency keeps its gain.
void Resample(const float *in, float *out, double ratio /* in rate / out rate */) {
    const double cut = ratio > 1.0 ? 1.0 / ratio : 1.0;
    for (uint32_t m = 0; m < kHrtfTaps; ++m) {
        const double t = m * ratio;
        double acc = 0.0;
        const int c = static_cast<int>(std::floor(t));
        for (int k = c - kSincHalf + 1; k <= c + kSincHalf; ++k) {
            if (k < 0 || k >= static_cast<int>(kHrtfTaps)) continue;
            const double x = (t - k) * cut;
            const double s = std::fabs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
            const double w = 0.5 + 0.5 * std::cos(kPi * (t - k) / (kSincHalf + 1));
            acc += in[k] * s * w * cut;
        }
        out[m] = static_cast<float>(acc * ratio);
    }
}

// One ring's two measurements either side of `az` (degrees clockwise from ahead), added at `w` of the whole.
void RingAdd(const HrtfSet *set, uint32_t ring, float az, float w, float *left, float *right) {
    if (w <= 0.0F) return;
    const uint32_t count = gFirst[ring + 1U] - gFirst[ring];
    uint32_t a0 = 0U, a1 = 0U;
    float t = 0.0F;
    if (count > 1U) {
        const float step = 360.0F / static_cast<float>(count);
        t = az / step;
        a0 = static_cast<uint32_t>(t);
        t -= static_cast<float>(a0);
        a0 %= count;
        a1 = (a0 + 1U) % count;
    }
    const float w0 = w * (1.0F - t), w1 = w * t;
    const float *p0 = set->Ir.data() + static_cast<size_t>(gFirst[ring] + a0) * 2U * kHrtfTaps;
    const float *p1 = set->Ir.data() + static_cast<size_t>(gFirst[ring] + a1) * 2U * kHrtfTaps;
    for (uint32_t k = 0; k < kHrtfTaps; ++k) {
        left[k] += w0 * p0[k] + w1 * p1[k];
        right[k] += w0 * p0[kHrtfTaps + k] + w1 * p1[kHrtfTaps + k];
    }
}

// The distance low-pass's coefficient (one pole, y += a (x - y)): its corner falls from kOpenHz to kFarHz by
// equal steps of pitch as `distant` goes 0 .. 1, and a is lifted toward 1 (no filter) by however near the corner
// is to open, so nothing jumps on the way.
float FarCoefficient(float distant, uint32_t rate) {
    const float t = std::clamp(distant, 0.0F, 1.0F);
    if (rate == 0U || !(t > 0.0F)) return 1.0F;
    const float fc = kOpenHz * std::pow(kFarHz / kOpenHz, t);
    const float af = 1.0F - std::exp(-6.2831853F * fc / static_cast<float>(rate));
    const float ao = 1.0F - std::exp(-6.2831853F * kOpenHz / static_cast<float>(rate));
    return std::min(1.0F, af + (1.0F - ao) * (1.0F - t));
}

inline float DotTaps(const float *h, const float *x) {
#if defined(__aarch64__)
    float32x4_t a0 = vdupq_n_f32(0.0F), a1 = a0, a2 = a0, a3 = a0;
    for (uint32_t k = 0; k < kHrtfTaps; k += 16U) {
        a0 = vfmaq_f32(a0, vld1q_f32(h + k), vld1q_f32(x + k));
        a1 = vfmaq_f32(a1, vld1q_f32(h + k + 4U), vld1q_f32(x + k + 4U));
        a2 = vfmaq_f32(a2, vld1q_f32(h + k + 8U), vld1q_f32(x + k + 8U));
        a3 = vfmaq_f32(a3, vld1q_f32(h + k + 12U), vld1q_f32(x + k + 12U));
    }
    return vaddvq_f32(vaddq_f32(vaddq_f32(a0, a1), vaddq_f32(a2, a3)));
#else
    float s0 = 0.0F, s1 = 0.0F, s2 = 0.0F, s3 = 0.0F;
    for (uint32_t k = 0; k < kHrtfTaps; k += 4U) {
        s0 += h[k] * x[k];
        s1 += h[k + 1U] * x[k + 1U];
        s2 += h[k + 2U] * x[k + 2U];
        s3 += h[k + 3U] * x[k + 3U];
    }
    return (s0 + s1) + (s2 + s3);
#endif
}

// Whether the filters need making again: the direction moved by more than about half a degree, or the blend
// toward the head's middle by more than a little.
bool EarsMoved(const EarState &state, const Ears &ears, float round) {
    const float d = state.Dir[0] * ears.Dir[0] + state.Dir[1] * ears.Dir[1] + state.Dir[2] * ears.Dir[2];
    return d < 0.99995F || std::fabs(state.Round - round) > 0.002F;
}

} // namespace

bool HrtfPresent() {
    return recomp_hrtf_data_rings >= 2U && recomp_hrtf_data_rings <= kMaxRings && recomp_hrtf_data_taps == kHrtfTaps;
}

const char *HrtfSource() { return recomp_hrtf_data_source; }

const HrtfSet *HrtfAt(uint32_t rate) {
    if (rate == 0U) return nullptr;
    std::scoped_lock lock(gLock);
    if (!Load()) return nullptr;
    if (std::fabs(static_cast<double>(rate) - gSets[0].Rate) <= 0.02 * gSets[0].Rate) return &gSets[0];
    for (uint32_t index = 1; index < gSetCount; ++index)
        if (gSets[index].Rate == rate) return &gSets[index];
    if (gSetCount == kMaxRates) return &gSets[0];
    const size_t responses = static_cast<size_t>(gFirst[gRings]) * 2U;
    HrtfSet &set = gSets[gSetCount];
    set.Rate = rate;
    set.Ir.resize(responses * kHrtfTaps);
    const double ratio = static_cast<double>(gSets[0].Rate) / static_cast<double>(rate);
    for (size_t index = 0; index < responses; ++index)
        Resample(gSets[0].Ir.data() + index * kHrtfTaps, set.Ir.data() + index * kHrtfTaps, ratio);
    ++gSetCount;
    std::fprintf(stderr, "TRIAEVUM_VR audio3d: measured ears resampled for %u Hz\n", rate);
    return &set;
}

void HrtfFilters(const HrtfSet *set, const float dir[3], float left[kHrtfTaps], float right[kHrtfTaps]) {
    std::memset(left, 0, sizeof(float) * kHrtfTaps);
    std::memset(right, 0, sizeof(float) * kHrtfTaps);
    if (set == nullptr || gState <= 0) {
        left[0] = right[0] = 1.0F;
        return;
    }
    const float y = std::clamp(dir[1], -1.0F, 1.0F);
    const float el = std::asin(y) * 57.2957795F;
    float az = std::atan2(dir[0], dir[2]) * 57.2957795F;
    if (az < 0.0F) az += 360.0F;
    if (!(az >= 0.0F && az < 360.0F)) az = 0.0F;
    if (el <= recomp_hrtf_data_ring_el[0]) {
        RingAdd(set, 0U, az, 1.0F, left, right);
        return;
    }
    if (el >= recomp_hrtf_data_ring_el[gRings - 1U]) {
        RingAdd(set, gRings - 1U, az, 1.0F, left, right);
        return;
    }
    uint32_t ring = 0U;
    while (ring + 1U < gRings && el > recomp_hrtf_data_ring_el[ring + 1U]) ++ring;
    const float t = (el - recomp_hrtf_data_ring_el[ring]) / (recomp_hrtf_data_ring_el[ring + 1U] - recomp_hrtf_data_ring_el[ring]);
    RingAdd(set, ring, az, 1.0F - t, left, right);
    RingAdd(set, ring + 1U, az, t, left, right);
}

Ears MeasuredEars(float x, float y, float z, float metres) {
    Ears ears;
    const float round = std::clamp((metres - kNearIn) / (kNearOut - kNearIn), 0.0F, 1.0F);
    const float n = std::sqrt(x * x + y * y + z * z);
    for (int ear = 0; ear < 2; ++ear) {   // 0 the left ear, 1 the right
        const float c = std::clamp(ear != 0 ? x : -x, -1.0F, 1.0F);
        const float theta = std::acos(c);
        const float path = theta < 1.5707963F ? 1.0F - c : 1.0F + theta - 1.5707963F;
        ears.Delay[ear] = round * path * kHeadRadius / kSoundSpeed;
    }
    ears.Dir[0] = n > 0.0F ? x / n : 0.0F;
    ears.Dir[1] = n > 0.0F ? y / n : 0.0F;
    ears.Dir[2] = n > 0.0F ? z / n : 1.0F;
    ears.Round = round;
    return ears;
}

void RunEars(EarState &state, const Ears &ears, const float gainTo[2], const HrtfSet *hrtf, uint32_t rate,
             const float *in, float *out, uint32_t frames) {
    if (frames == 0U || rate == 0U) return;
    const bool fresh = !state.Live;
    const float lowTo = FarCoefficient(ears.Distant, rate);
    if (fresh) {
        state = EarState{};
        state.Live = true;
        state.LowA = lowTo;
    }
    const float lowFrom = state.LowA, lowStep = (lowTo - lowFrom) / static_cast<float>(frames);
    state.LowA = lowTo;
    const bool lowPass = lowFrom < 1.0F || lowTo < 1.0F;
    // Only the difference between the ears is heard: the delay both share is taken off, so the nearer ear reads
    // whole frames and only the far one is read between two.
    const float common = std::max(0.0F, std::min(ears.Delay[0], ears.Delay[1]));
    float delayFrom[2], delayStep[2], gainFrom[2], gainStep[2];
    for (int ear = 0; ear < 2; ++ear) {
        const float to = std::clamp((ears.Delay[ear] - common) * static_cast<float>(rate), 0.0F,
                                    static_cast<float>(kEarRing - 2U));
        if (fresh) state.Delay[ear] = to, state.Gain[ear] = gainTo[ear];
        delayFrom[ear] = state.Delay[ear];
        delayStep[ear] = (to - delayFrom[ear]) / static_cast<float>(frames);
        state.Delay[ear] = to;
        gainFrom[ear] = state.Gain[ear];
        gainStep[ear] = (gainTo[ear] - gainFrom[ear]) / static_cast<float>(frames);
        state.Gain[ear] = gainTo[ear];
    }
    // The filters for the direction now; when it moved, the block is heard through the old and the new, faded
    float next[2][kHrtfTaps];
    bool fade = false;
    const float round = std::clamp(ears.Round, 0.0F, 1.0F);
    if (!state.HaveFilter || EarsMoved(state, ears, round)) {
        HrtfFilters(hrtf, ears.Dir, next[0], next[1]);
        for (int ear = 0; ear < 2; ++ear) {
            for (uint32_t k = 0; k < kHrtfTaps; ++k) next[ear][k] *= round;
            next[ear][0] += 1.0F - round;
        }
        if (state.HaveFilter) fade = true;
        else std::memcpy(state.Filter, next, sizeof(state.Filter));
        state.HaveFilter = true;
        std::memcpy(state.Dir, ears.Dir, sizeof(state.Dir));
        state.Round = round;
    }
    for (uint32_t frame = 0; frame < frames; ++frame) {
        float x = in[frame];
        const float step = static_cast<float>(frame + 1U);
        const float fadeW = step / static_cast<float>(frames);
        if (lowPass) {
            state.LowY += (lowFrom + lowStep * step) * (x - state.LowY);
            x = state.LowY;
        } else {
            state.LowY = x;   // open: kept level with the sound, to close smoothly
        }
        state.HistoryPos = state.HistoryPos != 0U ? state.HistoryPos - 1U : kHrtfTaps - 1U;
        state.Ring[state.Pos & (kEarRing - 1U)] = x;
        for (int ear = 0; ear < 2; ++ear) {
            const float d = delayFrom[ear] + delayStep[ear] * step;
            const uint32_t back = static_cast<uint32_t>(d), at = state.Pos - back;
            const float t = d - static_cast<float>(back);
            const float heard = state.Ring[at & (kEarRing - 1U)] * (1.0F - t) + state.Ring[(at - 1U) & (kEarRing - 1U)] * t;
            float *history = state.History[ear];
            history[state.HistoryPos] = history[state.HistoryPos + kHrtfTaps] = heard;
            float y = DotTaps(state.Filter[ear], history + state.HistoryPos);
            if (fade) y += fadeW * (DotTaps(next[ear], history + state.HistoryPos) - y);
            out[2U * frame + static_cast<uint32_t>(ear)] += y * (gainFrom[ear] + gainStep[ear] * step);
        }
        ++state.Pos;
    }
    if (fade) std::memcpy(state.Filter, next, sizeof(state.Filter));
}

} // namespace Oot3dA32Window::Audio3d
