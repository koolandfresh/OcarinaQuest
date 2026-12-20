// Copyright TriAevum contributors
// SPDX-License-Identifier: GPL-3.0-or-later

//! `build_topscreen_texture_override_pack.build_texture_pack`: the O3TU v2
//! pack the `--topscreen-texture-overrides` launch option points at.
//!
//! Layout: `O3TU`, `<III>` version 2, native override count, profile texture
//! count; per profile texture `<IHHB3xIQ>` semantic length, width, height,
//! PICA format, payload length, FNV-1a 64 of the payload; then the UTF-8
//! semantic and the raw payload. The pack carries no texture: the runtime
//! composes the HUD sheet from the game's own RomFS textures and its own
//! drawings, so both counts are zero and the pack is its 16-byte header.

/// O3TU pack version.
const VERSION: u32 = 2;

/// The empty O3TU v2 pack: no native override, no profile texture.
pub fn build_texture_pack() -> Vec<u8> {
    let mut output = b"O3TU".to_vec();
    for value in [VERSION, 0, 0] {
        output.extend(value.to_le_bytes());
    }
    output
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn empty_pack_is_the_sixteen_byte_header() {
        assert_eq!(build_texture_pack(), b"O3TU\x02\0\0\0\0\0\0\0\0\0\0\0");
    }
}
