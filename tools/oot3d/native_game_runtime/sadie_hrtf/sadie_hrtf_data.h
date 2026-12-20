#pragma once

// The measured head-related impulse responses (sadie_hrtf_data.cpp; source and terms in README.md and LICENSE
// beside it): per elevation ring, ascending, per azimuth clockwise from ahead, evenly spaced, the left ear's
// recomp_hrtf_data_taps taps then the right ear's, as 16-bit numbers times recomp_hrtf_data_scale.

#include <cstdint>

extern const uint32_t recomp_hrtf_data_rate, recomp_hrtf_data_taps, recomp_hrtf_data_rings;
extern const float recomp_hrtf_data_ring_el[];
extern const uint16_t recomp_hrtf_data_ring_count[];
extern const float recomp_hrtf_data_scale;
extern const int16_t recomp_hrtf_data[];
extern const char recomp_hrtf_data_source[];
