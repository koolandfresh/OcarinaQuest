// Read-only check unless the parent supplies a fresh staging directory.
use forge_base::{hashing, CancelToken, ErrorKind, ForgeError};
use serde_json::Value;
use std::{
    fs::File,
    io::{Read, Seek, SeekFrom},
    path::Path,
    process::ExitCode,
};

fn status(e: ForgeError) -> u8 {
    match e.kind {
        ErrorKind::EncryptedInput => 3,
        ErrorKind::InvalidInput | ErrorKind::UnsupportedFormat => 2,
        _ => 5,
    }
}
fn digest(mut r: impl Read, cancel: &CancelToken) -> Result<String, u8> {
    let (_, hash) = hashing::sha256_reader(&mut r, cancel).map_err(status)?;
    Ok(hashing::hex(&hash))
}

fn check(path: &Path, stage: Option<&Path>) -> Result<&'static str, u8> {
    let cancel = CancelToken::new();
    let base: Value = serde_json::from_str(include_str!(
        "../../../triaevum_release/supported_revisions.json"
    ))
    .unwrap();
    let coverage: Value = serde_json::from_str(include_str!(
        "../../../triaevum_release/input_coverage/coverage.json"
    ))
    .unwrap();
    let mut candidates = Vec::new();
    for v in base["recipes"].as_array().unwrap() {
        if v["id"].as_str().unwrap().starts_with("oot3d-eur-") {
            candidates.push(("EUR", &v["inputs"]));
        }
    }
    for binding in coverage["bindings"].as_array().unwrap() {
        let v = &binding["input"];
        if v["id"].as_str().unwrap().starts_with("oot3d-usa-") {
            candidates.push(("USA", &v["input_adapter"]["source_inputs"]));
        }
    }
    let open = |p: &Path| -> Result<(File, u64), u8> {
        let mut_file = File::open(p).map_err(|_| 5u8)?;
        let info = mut_file.metadata().map_err(|_| 5u8)?;
        if !info.is_file() {
            return Err(2);
        }
        Ok((mut_file, info.len()))
    };
    let mut program_data = None;
    let (code, header, mut romfs, length) = if path.is_dir() {
        let read_small = |name: &str, kind: &str| -> Result<String, u8> {
            let (file, size) = open(&path.join(name)).map_err(|_| 6u8)?;
            if !candidates.iter().any(|(_, v)| v[kind]["bytes"] == size) {
                return Err(4);
            }
            digest(file, &cancel)
        };
        let (file, size) = open(&path.join("romfs.bin")).map_err(|_| 6u8)?;
        (
            read_small("code.bin", "code")?,
            read_small("exheader.bin", "exheader")?,
            file,
            size,
        )
    } else {
        if !forge_rom::is_supported_rom_path(path) {
            return Err(2);
        }
        let (mut file, size) = open(path)?;
        if size < 512 {
            return Err(2);
        }
        let layout = forge_rom::find_title_layout(&mut file, size, &cancel).map_err(status)?;
        if !candidates.iter().any(|(_, v)| {
            v["romfs"]["bytes"] == layout.romfs_size
                && layout.code_size <= v["code"]["bytes"].as_u64().unwrap()
        }) {
            return Err(4);
        }
        let (head, program) =
            forge_rom::read_title_executable(&mut file, &layout, &cancel).map_err(status)?;
        file.seek(SeekFrom::Start(layout.romfs_offset))
            .map_err(|_| 5u8)?;
        let hashes = (hashing::sha256_hex(&program), hashing::sha256_hex(&head));
        program_data = Some((program, head));
        (hashes.0, hashes.1, file, layout.romfs_size)
    };
    candidates.retain(|(_, v)| {
        v["code"]["sha256"] == code
            && v["exheader"]["sha256"] == header
            && v["romfs"]["bytes"] == length
    });
    if candidates.is_empty() {
        return Err(4);
    }
    if let Some(dir) = stage {
        use std::io::Write;
        // Private staging only. Never replace an existing file, even on retry.
        if !candidates.iter().any(|(region, _)| *region == "EUR") {
            return Err(4);
        }
        std::fs::create_dir(dir).map_err(|_| 7u8)?;
        let write = |name: &str, source: &mut dyn Read, size: u64| -> Result<(), u8> {
            let mut dest = File::create_new(dir.join(name)).map_err(|_| 7u8)?;
            let count = std::io::copy(&mut source.take(size), &mut dest).map_err(|_| 7u8)?;
            dest.flush().map_err(|_| 7u8)?;
            if count != size {
                return Err(5);
            }
            Ok(())
        };
        if let Some((program, head)) = program_data {
            write("code.bin", &mut &program[..], program.len() as u64)?;
            write("exheader.bin", &mut &head[..], head.len() as u64)?;
        } else {
            for name in ["code.bin", "exheader.bin"] {
                let (mut f, n) = open(&path.join(name))?;
                write(name, &mut f, n)?;
            }
        }
        write("romfs.bin", &mut romfs, length)?;
        // Re-open and verify the exact staged bytes before publishing.
        return check(dir, None);
    }
    let hash = digest((&mut romfs).take(length), &cancel)?;
    candidates
        .into_iter()
        .find(|(_, v)| v["romfs"]["sha256"] == hash)
        .map(|(region, _)| region)
        .ok_or(4)
}

fn main() -> ExitCode {
    let Some(path) = std::env::args_os().nth(1) else {
        return ExitCode::from(2);
    };
    let args: Vec<_> = std::env::args_os().skip(2).collect();
    let dest = match args.as_slice() {
        [] => None,
        [flag, dir] if flag == "--stage" => Some(Path::new(dir)),
        _ => return ExitCode::from(2),
    };
    match check(Path::new(&path), dest) {
        Ok(region) => {
            println!("{region}");
            ExitCode::SUCCESS
        }
        Err(code) => ExitCode::from(code),
    }
}
