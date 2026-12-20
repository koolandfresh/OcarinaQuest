# SADIE KU100 HRIRs (measured ears)

`sadie_hrtf_data.cpp` is derived from the SADIE database (Spatial Audio for
Domestic Interactive Entertainment), University of York: the Neumann KU100
dummy head (Subject_002), diffuse-field compensated, 48 kHz, as shipped in
Google's Resonance Audio
(`third_party/SADIE_hrtf_database/WAV/Subject_002/DFC/48K_24bit`, commit
4556a46), under the Apache License, Version 2.0 (`LICENSE` here, copied from
that folder).

Reference, as the database asks whenever it is used in original or modified
form:

> C. Armstrong, L. Thresh, D. Murphy and G. Kearney, "A Perceptual Evaluation
> of Individual and Non-Individual HRTFs: A Case Study of the SADIE II
> Database", *Applied Sciences* 8(11), 2029 (2018), doi:10.3390/app8112029.

Changed from the original: only the regular rings (every 10 degrees of
elevation from -70 to +80, every 5 degrees of azimuth, and the poles), each
response made minimum-phase, resampled to 44.1 kHz, cut to 64 taps, scaled so
a sound straight ahead keeps its loudness, and stored as 16-bit numbers. The
table was made by TimeSplitters 2 VR (`tools/hrtf/make_hrtf_table.py`, its
`src/hle/audio_hrtf_data.c`) and is copied here unchanged apart from the
file's first comment lines and its `#include`. The WAV files themselves are
not in this repository. No game data is used.

The table is used by the virtual-reality mode's directional sound
(`../oot3d_vr_audio3d_ears.cpp`).
