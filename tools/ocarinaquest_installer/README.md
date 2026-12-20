# OcarinaQuest Installer preview

The x64 wizard imports a verified European cartridge, updates a previous cartridge installation or adds VR to an existing prepared game. See the [player guide](Preview.txt).

## Build the Windows adapter

Generate the European block inventory and metadata using the [build guide](../../BUILDING.md) with your own verified input. From the checkout root run the following on Linux with LLVM-MinGW on PATH. Use a private build directory outside the source checkout.

```bash
bash tools/ocarinaquest_installer/build_cpu.sh "$PWD/../pc-work"
python3 tools/ocarinaquest_installer/pack_pc.py "$OQ_METADATA" "$PWD/../pc-work/ocarinaquest_cpu.dll" "$SUPPORT_DLL_DIR" "$PWD/../pc-work/support.zip"
```

Use the same libc++.dll, libunwind.dll and shaderc_shared.dll as the Windows runtime build. The adapter executes the locally verified A32 instructions through the project CPU implementation. It does not contain a translated game or a recorded shader cache.

## Build the wizard

Use a VS 2022 x64 Developer PowerShell with C++17, Python 3, Rust (MSVC), a .NET SDK with Windows Desktop targeting support and the .NET 8 x64 runtime packs. From this directory run

```powershell
python make_art.py
cargo build --locked --release --manifest-path verify/Cargo.toml
dotnet publish Installer.csproj -c Release -o bin/preview -p:PcSupport="C:\path\to\support.zip" -p:PcRuntime="C:\path\to\OcarinaQuest-VR.exe"
```

Supply the absolute path of the PC VR runtime built from this revision. Without PcRuntime the build is limited to checks. The Windows Desktop runtime is bundled in the published app. Keep the published folder together. The verifier is a separate executable so a cancelled check can terminate immediately. Build products and generated art stay outside Git.

- The art generator compiles the procedural palette, noise and bevel code from `../oot3d/native_game_runtime/oot3d_vr_stone.cpp`. It depends on the current declarations and their order. Review the preview again after upstream palette or generator changes. The fonts come from the menu and the icon from the Quest launcher.
- The verifier uses Forge's cartridge reader and the current supported revisions and input coverage catalogues. It hashes the program, header and ROM filesystem, including the original US source identity before conversion. It only handles already decrypted copies. Exit codes 2, 3, 4, 5 and 6 mean wrong input, encrypted, unsupported, read failure and incomplete folder respectively. Exit 7 indicates a staging failure. Exit 0 prints EUR or USA.
- System checks query a known local ADB installation for device status and available data space, and check the registered Windows OpenXR runtime library. The 2 GiB headset and 2 GiB PC allowances are estimates. They do not check GPU compatibility, grant device permissions or establish that a full install will fit.
- Save check results writes a user-selected text summary. It omits the game path and headset identifier.

## Verification

Run the packaged executable with `--preview <output-directory>` for off-screen platform and file picker captures. With `--check-ui <output-directory> <game-file>` it checks platform switching, invalid input, a real file, the device and PC checks, the review page and navigating back to change platform. This test uses the actual local environment. Missing devices are normal user-facing outcomes. The screenshot folder can contain local filenames and stays private. Both commands exit zero on success.

## PC VR installation

After confirmation the wizard scans the selected installation for a single matching base profile and executable. It validates the prepared game files and checks the plugin against its directory hash. It stages the embedded PC VR runtime and compares its SHA-256 before moving it into place. The new launch profile keeps the existing resource, shader, save and settings paths and adds `--vr`. Setup refuses to replace existing files. For Quest use the standalone APK.

For a cartridge installation the verifier stages the three input files and rehashes them before publication. The installer checks existing program files against its previous receipt. Mutable settings, saves and learned caches are outside that receipt. Test a fresh import, a repeat update, a modified-file refusal and a cancellation in disposable directories. The prepared-folder path retains its original two-file installation contract.
