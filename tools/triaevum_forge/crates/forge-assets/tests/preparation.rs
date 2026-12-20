// Copyright TriAevum contributors
// SPDX-License-Identifier: GPL-3.0-or-later

//! Reuse, invalidation and failure behavior of the preparation stages,
//! translated from test_topscreen_assets.py, test_water_textures.py, test_scene_lights.py and test_interior_sun.py.

use std::cell::{Cell, RefCell};
use std::path::{Path, PathBuf};

use forge_assets::interior_sun::{prepare_interior_sun, InteriorSunService, NativeRun, PrebuildCommand};
use forge_assets::{scene_lights, topscreen, water};
use forge_base::{CancelToken, ForgeError, Result};
use serde_json::{json, Value};

struct Package {
    _directory: tempfile::TempDir,
    root: PathBuf,
    data: PathBuf,
}

fn package() -> Package {
    let directory = tempfile::tempdir().unwrap();
    Package { root: directory.path().join("package"), data: directory.path().join("data"), _directory: directory }
}

fn recipe() -> Value {
    json!({"title": topscreen::TITLE, "inputs": {"romfs": {"sha256": "a".repeat(64)}}})
}

fn png(width: u32, height: u32) -> Vec<u8> {
    let mut data = b"\x89PNG\r\n\x1a\n".to_vec();
    data.extend(13u32.to_be_bytes());
    data.extend(b"IHDR");
    data.extend(width.to_be_bytes());
    data.extend(height.to_be_bytes());
    data.extend([8, 6, 0, 0, 0]);
    data.extend(b"fixture");
    data
}

fn prepare(package: &Package, hd: Option<&Path>, messages: &mut Vec<String>) -> Result<Option<PathBuf>> {
    topscreen::prepare_topscreen_assets(
        &package.data,
        &recipe(),
        hd,
        &mut |_, text| messages.push(text.to_string()),
        &CancelToken::new(),
    )
}

#[test]
fn topscreen_assets_install_reuse_and_repair() {
    let package = package();
    let mut messages = Vec::new();
    let pack = prepare(&package, None, &mut messages).unwrap().unwrap();
    // The pack carries no texture, and nothing else is installed beside it: no font pack.
    assert_eq!(std::fs::read(&pack).unwrap(), b"O3TU\x02\0\0\0\0\0\0\0\0\0\0\0");
    let mut installed: Vec<String> = std::fs::read_dir(pack.parent().unwrap())
        .unwrap()
        .map(|entry| entry.unwrap().file_name().into_string().unwrap())
        .collect();
    installed.sort();
    assert_eq!(installed, ["atlas_overrides.o3tu", "import.json"]);
    assert!(topscreen::topscreen_ui_atlas_hd(Some(&pack)).is_none());
    let receipt: Value = serde_json::from_slice(&std::fs::read(pack.with_file_name("import.json")).unwrap()).unwrap();
    assert_eq!(
        receipt,
        json!({
            "source": {
                "import_version": topscreen::IMPORT_VERSION,
                "ui_atlas_hd_sha256": null,
                "romfs_sha256": "a".repeat(64),
            },
            "pack_sha256": receipt["pack_sha256"],
        })
    );
    assert_eq!(messages, ["Preparing the TopScreen data folder...".to_string()]);

    // Reused while the receipt matches.
    assert_eq!(prepare(&package, None, &mut messages).unwrap().unwrap(), pack);
    assert_eq!(messages.len(), 1);

    // A tampered pack is written again.
    std::fs::write(&pack, b"O3TU tampered").unwrap();
    prepare(&package, None, &mut messages).unwrap();
    assert_eq!(messages[1..], ["Preparing the TopScreen data folder...".to_string()]);
    assert_eq!(std::fs::read(&pack).unwrap(), b"O3TU\x02\0\0\0\0\0\0\0\0\0\0\0");

    // The HD UI atlas from the texture pack makes another folder.
    let atlas = package.root.join("pack/ui.png");
    std::fs::create_dir_all(atlas.parent().unwrap()).unwrap();
    std::fs::write(&atlas, png(4096, 2048)).unwrap();
    let hd_pack = prepare(&package, Some(&atlas), &mut messages).unwrap().unwrap();
    assert_ne!(hd_pack, pack);
    assert_eq!(std::fs::read(topscreen::topscreen_ui_atlas_hd(Some(&hd_pack)).unwrap()).unwrap(), png(4096, 2048));
    assert!(messages.iter().any(|text| text.contains("HD UI texture pack")));
    std::fs::write(&atlas, png(2048, 1024)).unwrap();
    let changed = prepare(&package, Some(&atlas), &mut messages).unwrap().unwrap();
    assert_eq!(std::fs::read(topscreen::topscreen_ui_atlas_hd(Some(&changed)).unwrap()).unwrap(), png(2048, 1024));
}

#[test]
fn topscreen_assets_need_no_font_and_remove_an_earlier_font_pack() {
    // The package and the RomFS hold no font file at all.
    let package = package();
    assert!(!package.root.exists());
    let pack = prepare(&package, None, &mut Vec::new()).unwrap().unwrap();
    let mut files = Vec::new();
    collect(&package.data, &mut files);
    assert!(!files.iter().any(|path| path.ends_with("font_coverage.zip") || path.ends_with("fonts_import.json")));

    // The font pack of an earlier preparation is neither required nor kept.
    for name in topscreen::RETIRED_FONT_FILES {
        std::fs::write(pack.with_file_name(name), b"earlier preparation").unwrap();
    }
    let mut messages = Vec::new();
    assert_eq!(prepare(&package, None, &mut messages).unwrap().unwrap(), pack);
    assert!(messages.is_empty());
    for name in topscreen::RETIRED_FONT_FILES {
        assert!(!pack.with_file_name(name).exists(), "{name}");
    }
}

fn collect(directory: &Path, out: &mut Vec<PathBuf>) {
    for entry in std::fs::read_dir(directory).into_iter().flatten().flatten() {
        if entry.path().is_dir() {
            collect(&entry.path(), out);
        } else {
            out.push(entry.path());
        }
    }
}

#[test]
fn catalogs_are_reused_while_their_receipts_match() {
    let directory = tempfile::tempdir().unwrap();
    let romfs = directory.path().join("romfs");
    std::fs::create_dir_all(romfs.join("scene")).unwrap();
    let data = directory.path().join("data");
    let recipe = json!({"inputs": {"romfs": {"sha256": "ab".repeat(32)}}});
    let cancel = CancelToken::new();
    let reports = Cell::new(0);
    let mut count = |_: &str, _: &str| reports.set(reports.get() + 1);
    let catalog = water::prepare_water_textures(&data, &recipe, &romfs, &mut count, &cancel).unwrap().unwrap();
    assert_eq!(std::fs::read(&catalog).unwrap(), b"triaevum-water-textures 1\n");
    water::prepare_water_textures(&data, &recipe, &romfs, &mut count, &cancel).unwrap();
    assert_eq!(reports.get(), 1);
    std::fs::write(&catalog, b"tampered").unwrap();
    water::prepare_water_textures(&data, &recipe, &romfs, &mut count, &cancel).unwrap();
    assert_eq!(reports.get(), 2);
    assert_eq!(std::fs::read(&catalog).unwrap(), b"triaevum-water-textures 1\n");
    assert!(water::prepare_water_textures(&data, &json!({}), &romfs, &mut count, &cancel).unwrap().is_none());

    let lights =
        scene_lights::prepare_scene_lights(&data, &recipe, &romfs, None, &mut count, &cancel).unwrap().unwrap();
    assert_eq!(std::fs::read(&lights).unwrap(), br#"{"schema":"triaevum.scene-lights","version":1,"rooms":[]}"#);
    scene_lights::prepare_scene_lights(&data, &recipe, &romfs, None, &mut count, &cancel).unwrap();
    assert_eq!(reports.get(), 3);
    let receipt: Value =
        serde_json::from_slice(&std::fs::read(lights.with_file_name("receipt.json")).unwrap()).unwrap();
    assert_eq!(receipt["source"]["generator_revision"], scene_lights::GENERATOR_REVISION);
    assert!(scene_lights::prepare_scene_lights(&data, &json!({}), &romfs, None, &mut count, &cancel)
        .unwrap()
        .is_none());
}

/// A runtime double that writes a valid empty RSSH shell and its result.
struct FakeRuntime {
    sha256: RefCell<String>,
    calls: RefCell<Vec<PrebuildCommand>>,
    status: i32,
    mutate: Box<dyn Fn(&mut Value)>,
}

impl FakeRuntime {
    fn new() -> Self {
        Self {
            sha256: RefCell::new("1".repeat(64)),
            calls: RefCell::new(Vec::new()),
            status: 0,
            mutate: Box::new(|_| {}),
        }
    }
}

impl InteriorSunService for FakeRuntime {
    fn runtime_sha256(&self) -> Result<String> {
        Ok(self.sha256.borrow().clone())
    }

    fn prebuild(&self, command: &PrebuildCommand, _: &CancelToken) -> Result<NativeRun> {
        self.calls.borrow_mut().push(command.clone());
        if self.status != 0 {
            return Ok(NativeRun { status: self.status, stdout: String::new(), stderr: "failure".into() });
        }
        let relative = "shadow-shells/0000000000000001.bin";
        let path = command.cache_directory.join(relative);
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        let mut shell = b"RSSH".to_vec();
        shell.extend(3u32.to_le_bytes());
        shell.extend(1u64.to_le_bytes());
        for value in [64u32, 512, 0, 0, 1, 0] {
            shell.extend(value.to_le_bytes());
        }
        shell.extend(0u64.to_le_bytes());
        std::fs::write(&path, shell).unwrap();
        let mut result = json!({"format": "triaevum_interior_sun_v1", "criterion_version": 3, "game_booted": false,
            "cache_directory": command.cache_directory.to_string_lossy(), "rooms": 1, "fallback": 0,
            "entries": [{"status": "built", "fingerprint": "0000000000000001", "interior": true, "path": relative}]});
        (self.mutate)(&mut result);
        std::fs::write(&command.manifest, result.to_string()).unwrap();
        Ok(NativeRun::default())
    }
}

fn sun(
    runtime: &FakeRuntime,
    root: &Path,
    identity: &str,
    table: Option<&Path>,
) -> Result<serde_json::Map<String, Value>> {
    prepare_interior_sun(
        runtime,
        &root.join("data"),
        &root.join("user-romfs"),
        identity,
        &root.join("renderer-cache"),
        table,
        &mut |_, _| {},
        &CancelToken::new(),
    )
}

fn receipts(root: &Path) -> usize {
    std::fs::read_dir(root.join("data/interior-sun"))
        .map(|entries| entries.flatten().filter(|e| e.path().extension().is_some_and(|x| x == "json")).count())
        .unwrap_or(0)
}

#[test]
fn interior_sun_reuses_and_regenerates() {
    let directory = tempfile::tempdir().unwrap();
    let root = directory.path();
    let runtime = FakeRuntime::new();
    let a = "a".repeat(64);
    assert_eq!(sun(&runtime, root, &a, None).unwrap()["receipt_reused"], false);
    assert_eq!(sun(&runtime, root, &a, None).unwrap()["receipt_reused"], true);
    assert_eq!(runtime.calls.borrow().len(), 1);
    let shell = root.join("renderer-cache/shadow-shells/0000000000000001.bin");
    let mut data = std::fs::read(&shell).unwrap();
    *data.last_mut().unwrap() ^= 1;
    std::fs::write(&shell, &data).unwrap();
    assert_eq!(sun(&runtime, root, &a, None).unwrap()["receipt_reused"], false);
    std::fs::remove_file(&shell).unwrap();
    assert_eq!(sun(&runtime, root, &a, None).unwrap()["receipt_reused"], false);
    assert_eq!(runtime.calls.borrow().len(), 3);
    let arguments = runtime.calls.borrow()[0].arguments();
    assert_eq!(arguments[0], "--prebuild-interior-sun");
    assert!(!arguments.contains(&"--mask-table".into()));

    // Another RomFS or runtime is another identity.
    let b = "b".repeat(64);
    assert_eq!(sun(&runtime, root, &b, None).unwrap()["receipt_reused"], false);
    *runtime.sha256.borrow_mut() = "2".repeat(64);
    assert_eq!(sun(&runtime, root, &b, None).unwrap()["receipt_reused"], false);
    assert!(sun(&runtime, root, "not-hex", None).is_err());

    // A release mask table is passed and bound to the receipt.
    let table = root.join("interior-sun.masks");
    std::fs::write(&table, b"first table").unwrap();
    assert_eq!(sun(&runtime, root, &a, Some(&table)).unwrap()["receipt_reused"], false);
    assert_eq!(sun(&runtime, root, &a, Some(&table)).unwrap()["receipt_reused"], true);
    std::fs::write(&table, b"second table").unwrap();
    assert_eq!(sun(&runtime, root, &a, Some(&table)).unwrap()["receipt_reused"], false);
    let last = runtime.calls.borrow().last().unwrap().arguments();
    assert!(last.contains(&"--mask-table".into()));
}

/// Issue #124: a moved installation reuses its interior sun (the cache moved
/// with it) instead of preparing the rooms again, and keeps one receipt; a
/// changed shell still prepares again.
#[test]
fn interior_sun_follows_a_moved_installation() {
    let directory = tempfile::tempdir().unwrap();
    let runtime = FakeRuntime::new();
    let a = "a".repeat(64);
    let run = |installation: &Path| {
        prepare_interior_sun(
            &runtime,
            &installation.join("data"),
            &installation.join("data/sources/romfs.bin"),
            &a,
            &installation.join("data/cache/renderer"),
            None,
            &mut |_, _| {},
            &CancelToken::new(),
        )
        .unwrap()
    };
    let before = directory.path().join("TriAevum");
    assert_eq!(run(&before)["receipt_reused"], false);
    let after = directory.path().join("moved here").join("Tri Aevum");
    std::fs::create_dir_all(after.parent().unwrap()).unwrap();
    std::fs::rename(&before, &after).unwrap();
    let moved = run(&after);
    assert_eq!(moved["receipt_reused"], true);
    assert_eq!(runtime.calls.borrow().len(), 1, "the rooms were prepared again");
    assert_eq!(receipts(&after), 1, "the earlier receipt was left behind");
    assert_eq!(run(&after)["receipt_reused"], true);
    let again = directory.path().join("again");
    std::fs::rename(&after, &again).unwrap();
    let shell = again.join("data/cache/renderer/shadow-shells/0000000000000001.bin");
    let mut data = std::fs::read(&shell).unwrap();
    *data.last_mut().unwrap() ^= 1;
    std::fs::write(&shell, &data).unwrap();
    assert_eq!(run(&again)["receipt_reused"], false, "a changed shell was adopted");
    assert_eq!(runtime.calls.borrow().len(), 2);
}

#[test]
fn interior_sun_rejects_invalid_results_without_a_receipt() {
    type Mutation = Box<dyn Fn(&mut Value)>;
    let mutations: Vec<Mutation> = vec![
        Box::new(|r| r["game_booted"] = json!(true)),
        Box::new(|r| r["criterion_version"] = json!(2)),
        Box::new(|r| r["entries"][0]["interior"] = json!(false)),
        Box::new(|r| r["entries"][0]["path"] = json!("../outside.bin")),
        Box::new(|r| r["entries"] = json!([])),
        Box::new(|r| r["rooms"] = json!(true)),
    ];
    for mutate in mutations {
        let directory = tempfile::tempdir().unwrap();
        let runtime = FakeRuntime { mutate, ..FakeRuntime::new() };
        let error: ForgeError = sun(&runtime, directory.path(), &"a".repeat(64), None).unwrap_err();
        assert!(error.message.starts_with("Invalid interior-sun"), "{}", error.message);
        assert_eq!(receipts(directory.path()), 0);
    }
    let directory = tempfile::tempdir().unwrap();
    let failing = FakeRuntime { status: 1, ..FakeRuntime::new() };
    let error = sun(&failing, directory.path(), &"a".repeat(64), None).unwrap_err();
    assert_eq!(error.message, "Interior-sun preparation failed: failure");
    assert_eq!(receipts(directory.path()), 0);

    // A documented native fallback is a valid, reusable result.
    let fallback = FakeRuntime {
        mutate: Box::new(|r| {
            r["fallback"] = json!(1);
            r["entries"] = json!([{"status": "fallback", "reason": "unsupported CMB geometry"}]);
        }),
        ..FakeRuntime::new()
    };
    let directory = tempfile::tempdir().unwrap();
    assert_eq!(sun(&fallback, directory.path(), &"a".repeat(64), None).unwrap()["fallback"], 1);
    assert_eq!(sun(&fallback, directory.path(), &"a".repeat(64), None).unwrap()["receipt_reused"], true);
}
