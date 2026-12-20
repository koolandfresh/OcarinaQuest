// Copyright TriAevum contributors
// SPDX-License-Identifier: GPL-3.0-or-later

//! `topscreen_assets.py`: the TopScreen data folder. The texture override pack
//! (empty: the runtime composes the HUD sheet), never executable patches, and
//! the HD UI atlas from the user's prepared HD UI texture pack when there is
//! one. No font pack is installed: the runtime draws its sharper font from the
//! RomFS font itself.

use std::path::{Path, PathBuf};

use forge_base::fsutil::{atomic_write_bytes, atomic_write_json, load_json_object};
use forge_base::hashing::{hex, sha256_file};
use forge_base::{CancelToken, ForgeError, Result};
use serde_json::{json, Map, Value};

use crate::pyvalue::{identity_key, py_eq};
use crate::texture_pack::build_texture_pack;
use crate::Report;

/// 6: the HD UI atlas comes from the HD UI texture pack.
/// 7: the runtime composes the HUD sheet; no SingleScreen atlas or Link animations are installed.
pub const IMPORT_VERSION: i64 = 7;
pub const TITLE: &str = "The Legend of Zelda: Ocarina of Time 3D";
pub const UI_ATLAS_HD: &str = "ui_atlas_hd.png";
/// Font files of earlier preparations beside the texture pack. The runtime
/// does not read them; a preparation removes them.
pub const RETIRED_FONT_FILES: [&str; 2] = ["font_coverage.zip", "fonts_import.json"];

fn sha256_hex_file(path: &Path, cancel: &CancelToken) -> Result<String> {
    Ok(hex(&sha256_file(path, cancel)?.1))
}

fn remove_if_present(path: &Path) -> Result<()> {
    match std::fs::remove_file(path) {
        Err(error) if error.kind() != std::io::ErrorKind::NotFound => {
            Err(ForgeError::io(format!("Cannot remove {}", path.display()), error))
        }
        _ => Ok(()),
    }
}

/// `checked_ui_atlas_hd`: a PNG with the HUD sheet's 2:1 aspect.
pub fn checked_ui_atlas_hd(path: &Path) -> Result<Vec<u8>> {
    let data = std::fs::read(path).map_err(|error| ForgeError::io(format!("Cannot read {}", path.display()), error))?;
    if data.get(..8) != Some(b"\x89PNG\r\n\x1a\n") || data.get(12..16) != Some(b"IHDR") {
        return Err(ForgeError::invalid(format!("The HD UI atlas is not a PNG: {}", path.display())));
    }
    let Some(size) = data.get(16..24) else {
        // Python's struct.error for a header cut inside IHDR.
        return Err(ForgeError::invalid(format!("The HD UI atlas is not a PNG: {}", path.display())));
    };
    let width = u32::from_be_bytes(size[..4].try_into().expect("four bytes"));
    let height = u32::from_be_bytes(size[4..].try_into().expect("four bytes"));
    if width < 512 || width % 512 != 0 || u64::from(width) != u64::from(height) * 2 {
        return Err(ForgeError::invalid(format!("The HD UI atlas has unexpected dimensions {width}x{height}")));
    }
    Ok(data)
}

/// The imported HD UI atlas beside a prepared texture pack.
pub fn topscreen_ui_atlas_hd(pack: Option<&Path>) -> Option<PathBuf> {
    beside(pack, UI_ATLAS_HD)
}

fn beside(pack: Option<&Path>, name: &str) -> Option<PathBuf> {
    let candidate = pack?.parent()?.join(name);
    candidate.is_file().then_some(candidate)
}

fn recipe_romfs_sha256(recipe: &Value) -> Result<&Value> {
    recipe
        .get("inputs")
        .and_then(|inputs| inputs.get("romfs"))
        .and_then(|romfs| romfs.get("sha256"))
        .ok_or_else(|| ForgeError::invalid("The recipe has no RomFS identity"))
}

fn receipt_matches(path: &Path, identity: &Value, pack: &Path, cancel: &CancelToken) -> Result<bool> {
    let receipt = load_json_object(path)?;
    if !receipt.get("source").is_some_and(|source| py_eq(source, identity)) {
        return Ok(false);
    }
    let digest = sha256_hex_file(pack, cancel)?;
    Ok(receipt.get("pack_sha256").and_then(Value::as_str) == Some(digest.as_str()))
}

/// `prepare_topscreen_assets`: the TopScreen texture override pack (empty: the
/// runtime composes the HUD sheet) and, from the prepared HD UI texture pack,
/// the HD UI atlas beside it. Other titles get `None`.
///
/// The RomFS identity is the recipe's, as in Python.
pub fn prepare_topscreen_assets(
    data_root: &Path,
    recipe: &Value,
    ui_atlas_hd: Option<&Path>,
    report: Report<'_>,
    cancel: &CancelToken,
) -> Result<Option<PathBuf>> {
    if recipe.get("title").and_then(Value::as_str) != Some(TITLE) {
        return Ok(None);
    }
    let hd_atlas_sha256 = ui_atlas_hd.map(|path| sha256_hex_file(path, cancel)).transpose()?;
    let romfs_sha256 = recipe_romfs_sha256(recipe)?.clone();
    let mut identity = Map::new();
    identity.insert("import_version".into(), json!(IMPORT_VERSION));
    identity.insert("ui_atlas_hd_sha256".into(), json!(hd_atlas_sha256));
    identity.insert("romfs_sha256".into(), romfs_sha256);
    let directory = data_root.join("mods").join("topscreen").join(identity_key(&identity)?);
    let identity = Value::Object(identity);
    let pack = directory.join("atlas_overrides.o3tu");
    let atlas_hd = directory.join(UI_ATLAS_HD);
    let receipt_path = directory.join("import.json");

    let textures_valid = pack.is_file()
        && receipt_path.is_file()
        && receipt_matches(&receipt_path, &identity, &pack, cancel)?
        && match &hd_atlas_sha256 {
            None => true,
            Some(expected) => atlas_hd.is_file() && sha256_hex_file(&atlas_hd, cancel)? == *expected,
        };
    for name in RETIRED_FONT_FILES {
        remove_if_present(&directory.join(name))?;
    }
    if textures_valid {
        return Ok(Some(pack));
    }

    std::fs::create_dir_all(&directory)
        .map_err(|error| ForgeError::io(format!("Cannot create {}", directory.display()), error))?;
    report("topscreen", "Preparing the TopScreen data folder...");
    atomic_write_bytes(&pack, &build_texture_pack())?;
    let mut receipt = Map::new();
    receipt.insert("source".into(), identity);
    receipt.insert("pack_sha256".into(), json!(sha256_hex_file(&pack, cancel)?));
    if let Some(source) = ui_atlas_hd {
        report("topscreen", "Installing the HD UI atlas from the HD UI texture pack...");
        atomic_write_bytes(&atlas_hd, &checked_ui_atlas_hd(source)?)?;
        receipt.insert("ui_atlas_hd_attribution".into(), json!("chubbycubby, OoT3D Vanilla UI/HUD"));
    } else {
        remove_if_present(&atlas_hd)?;
    }
    atomic_write_json(&receipt_path, &Value::Object(receipt))?;
    Ok(Some(pack))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn png_header(width: u32, height: u32) -> Vec<u8> {
        let mut data = b"\x89PNG\r\n\x1a\n".to_vec();
        data.extend(13u32.to_be_bytes());
        data.extend(b"IHDR");
        data.extend(width.to_be_bytes());
        data.extend(height.to_be_bytes());
        data.extend([8, 6, 0, 0, 0]);
        data.extend(b"fixture");
        data
    }

    #[test]
    fn hd_ui_atlas_must_be_a_two_to_one_png() {
        let directory = tempfile::tempdir().unwrap();
        for (name, atlas) in [
            ("square", png_header(2048, 2048)),
            ("odd", png_header(4000, 2000)),
            ("text", b"not a png at all, padded to the IHDR length".to_vec()),
        ] {
            let path = directory.path().join(format!("{name}.png"));
            std::fs::write(&path, atlas).unwrap();
            assert!(checked_ui_atlas_hd(&path).is_err(), "{name}");
        }
        let path = directory.path().join("native.png");
        std::fs::write(&path, png_header(512, 256)).unwrap();
        assert_eq!(checked_ui_atlas_hd(&path).unwrap(), png_header(512, 256));
    }

    #[test]
    fn other_title_does_not_install_oot3d_assets() {
        let directory = tempfile::tempdir().unwrap();
        let data = directory.path().join("data");
        let result = prepare_topscreen_assets(
            &data,
            &json!({"title": "Another title"}),
            None,
            &mut |_, _| {},
            &CancelToken::new(),
        )
        .unwrap();
        assert!(result.is_none());
        assert!(!data.exists());
    }
}
