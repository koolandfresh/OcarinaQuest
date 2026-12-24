# OcarinaQuest Installer

The x64 wizard imports a verified European cartridge, updates a previous cartridge installation or adds VR to an existing prepared game. See the [player guide](README.txt).

## Prepare the offline Windows compiler and VR data

Keep the output outside the source checkout. The packaging tools take no compiled game module as input. The compiler is built from pinned archives for [LLVM-MinGW 20260519 UCRT x64](https://github.com/mstorsjo/llvm-mingw/releases/download/20260519/llvm-mingw-20260519-ucrt-x86_64.zip) and [embeddable CPython 3.15.0 x64](https://www.python.org/ftp/python/3.15.0/python-3.15.0-embed-amd64.zip), the Windows x64 capstone 5.0.9 wheel installed in the packaging Python, project sources and the runtime build's nlohmann-json headers. Use the vcpkg triplet directory containing both include/nlohmann and share/nlohmann-json/copyright. From this directory run

```powershell
python pack_compiler.py $llvmArchive $pythonArchive $triplet "$work\compiler.zip"
python pack_pc.py $metadata $supportDllDir "$work\support.zip"
python pack_private_pc.py $privateReference "$work\vr-data.zip"
```

Use the same libc++.dll, libunwind.dll and shaderc_shared.dll as the Windows runtime. The reference installation supplies the verified ROM filesystem for matching native texture offsets and the VR inputs in PcVrData.json. For the Quest's pack, whose town files are its own (QuestVrData.json), run pack_private_pc.py with `--quest` on a reference that has those files. The build checks the archives before embedding them. Do not use legacy support or data packs.

## Build the wizard

Use a VS 2022 x64 Developer PowerShell with Python 3.14 or later (compression.zstd), Rust (MSVC), a .NET SDK with Windows Desktop targeting support and the x64 .NET 8 Desktop Runtime. Set $cxx to the extracted LLVM-MinGW x86_64-w64-mingw32-clang++.exe and $zstdSource to the Zstandard 1.5.6 source directory used for Quest. From this directory run

```powershell
python make_art.py
cargo build --locked --release --manifest-path verify/Cargo.toml
python build_unpack.py $cxx $zstdSource "$work\oq-unpack.dll"
dotnet publish Installer.csproj -p:PcDecoder="$work\oq-unpack.dll" -c Release -o "$work\preview" -p:PcSupport="$work\support.zip" -p:PrivatePcInputs="$work\vr-data.zip" -p:PcCompiler="$work\compiler.zip" -p:PcRuntime="C:\path\to\OcarinaQuest-VR.exe"
```

Supply the absolute path of the PC VR runtime built from this revision. Without PcRuntime the build is limited to checks. The published wizard includes the .NET 8 Desktop Runtime. Publish to an empty folder outside the checkout. Keep the published folder together. The verifier is a separate executable so a cancelled check can terminate immediately. Build products and generated art stay outside Git.

- The art generator compiles the procedural palette, noise and bevel code from `../oot3d/native_game_runtime/oot3d_vr_stone.cpp`. It depends on the current declarations and their order. Review the preview again after upstream palette or generator changes. The fonts come from the menu and the icon from the Quest launcher.
- The verifier uses Forge's cartridge reader and the current supported revisions and input coverage catalogues. It hashes the program, header and ROM filesystem, including the original US source identity before conversion. It only handles already decrypted copies. Exit codes 2, 3, 4, 5 and 6 mean wrong input, encrypted, unsupported, read failure and incomplete folder respectively. Exit 7 indicates a staging failure. Exit 0 prints EUR or USA.
- System checks query a known local ADB installation for device status and available data space, and check the registered Windows OpenXR runtime library. The 2 GiB headset and 5 GiB PC allowances are estimates. They do not check GPU compatibility, grant device permissions or establish that a full install will fit.
- Save check results writes a user-selected text summary. It omits the game path and headset identifier.

## Payload verification

Packaging validates the archive inventory before lossless Zstandard compression. The runtime and portable pack use a reversible SPIR-V filter. Each cached part must decompress with the Windows decoder and match the original SHA-256. Rebuild the decoder whenever pack_streams.cpp or the Zstandard sources change. Keep PcPackedDir private and use a separate directory for concurrent builds. Publishing checks the actual executable with `--check-payloads` and rejects a complete folder of 250 MB or larger.

## Verification

Run the packaged executable with `--preview <output-directory>` for off-screen platform and file picker captures. With `--check-ui <output-directory> <game-file>` it checks platform switching, invalid input, a real file, the device and PC checks, the review page and navigating back to change platform. This test uses the actual local environment. Missing devices are normal user-facing outcomes. The screenshot folder can contain local filenames and stays private. Both commands exit zero on success.

## PC VR installation

After confirmation the wizard scans the selected installation for a single matching base profile and executable. It validates the prepared game files and checks the plugin against its directory hash. It stages the embedded PC VR runtime and compares its SHA-256 before moving it into place. The new launch profile keeps the existing resource, shader, save and settings paths and adds `--vr`. Setup refuses to replace existing files. For Quest use the standalone APK.

For a cartridge installation the verifier stages the three input files and rehashes them before publication. Inside a temporary directory the bundled Python reads code.bin and exheader.bin, recovers the whole program and emits 256 balanced C++ shards. The bundled LLVM-MinGW compiles and links these with the runtime helpers. Only the resulting x64 game DLL goes into the game folder. Cancellation stops the entire compiler tree. Updates reuse a previously installed module only if its contents match LocalTitleSha. Recheck that digest with two independent Windows builds and a gameplay test whenever changing the toolchain or translation. The staged module is verified before publication. The installer checks existing program files against its previous receipt. Mutable settings, saves and learned caches are outside that receipt. Test a fresh import, a repeat update, a modified-file refusal and a cancellation in disposable directories. The prepared-folder path retains its original two-file installation contract.
