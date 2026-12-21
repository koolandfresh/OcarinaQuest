"""Collect notices from the locked Windows verifier dependencies at publish time."""
import json
from pathlib import Path
import subprocess
import sys
from zipfile import ZipFile


def collect():
    metadata = subprocess.check_output([
        "cargo", "metadata", "--locked", "--offline", "--format-version", "1",
        "--filter-platform", "x86_64-pc-windows-msvc", "--manifest-path",
        str(Path(__file__).parent / "verify/Cargo.toml"),
    ])
    sections = ["OcarinaQuest Windows verifier dependencies"]
    for package in json.loads(metadata)["packages"]:
        if package["source"] is None:
            continue
        name = f'{package["name"]} {package["version"]}'
        folder = Path(package["manifest_path"]).parent
        files = sorted(file for file in folder.iterdir() if file.is_file()
                       and file.name.upper().startswith(("LICENSE", "NOTICE", "COPYING")))
        if not files:
            raise RuntimeError(f"Missing license files for {name}")
        sections.append(f'{name} ({package["license"]})')
        for file in files:
            sections.extend((file.name, file.read_text(encoding="utf-8")))
    return "\n\n".join(sections)


if __name__ == "__main__":
    out = Path(sys.argv[1])
    out.write_text(collect(), encoding="utf-8")
    if len(sys.argv) > 2 and sys.argv[2]:
        notices = out.parent / 'OfflineCompiler'
        notices.mkdir(exist_ok=True)
        with ZipFile(sys.argv[2]) as tools:
            for component, source in [('CPython', 'py/LICENSE.txt'), ('Capstone', 'py/capstone/LICENSE.TXT'),
                                      ('LLVM', 'llvm/LICENSE.TXT'), ('nlohmann-json', 'json-license.txt')]:
                (notices / (component+'.txt')).write_bytes(tools.read(source))
