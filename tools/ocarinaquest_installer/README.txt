OcarinaQuest Installer  /  Windows x64  /  Version 1.4.0
By koolandfresh  /  github.com/koolandfresh/OcarinaQuest

The Windows x64 installer includes the .NET 8 Desktop Runtime.
No separate .NET installation is required. Game compilation runs locally.

Extract the entire download before opening OcarinaQuest Installer.exe.
Keep oq-verify.exe and LICENSES beside it. This Windows installer is unsigned.

Install PC VR
1. Select PC VR. Choose your decrypted European .3ds or .cci file.
   You can also choose a folder containing code.bin, exheader.bin and romfs.bin.
2. Review the OpenXR and storage checks. Use an empty folder with at least
   5 GiB free. By default the game goes in %LOCALAPPDATA%\OcarinaQuest\PCVR.
3. Select Install PC VR and confirm. Your original game file stays in place.
4. Connect your headset and open OcarinaQuest-VR.exe in the game folder.
   Initial graphics preparation can take several minutes. You may see
   stutters as effects appear for the first time.

Setup verifies your game and compiles a native Windows module on your PC.
Everything needed for compilation runs offline. The first build can take
10 to 20 minutes on a recent gaming PC. Slower PCs may take longer. The progress display
shows the current step and file count. You can cancel during compilation.

Setup also reconstructs the VR town scenes using your game's textures.
It checks the resulting files before switching to the new installation.

Update a cartridge installation
Close the game. Use Choose folder to select the folder containing
OcarinaQuest.install.json. Select Update PC VR. Keep the receipt in place.
Setup reuses a verified local module when it matches this version.
Your saves, settings and renderer cache stay in the data folder.
If setup detects modified program files, use a separate empty folder.

Existing prepared game
Choose a trusted folder containing the base game executable and data.
Keep that folder as the destination. Setup adds OcarinaQuest-VR.exe and
data/OcarinaQuest-VR.launch.json. It shares the base saves and settings.
Remove only these two added files to undo this option. This older setup
does not support in-place updates.

HD texture packs
OcarinaQuest can use your own texture pack in the Azahar (Citra) custom
texture format. No pack is included. After installing, create a folder
named Textures beside OcarinaQuest-VR.exe and copy the pack into it.
You can copy the whole unpacked pack or only its texture folder.
The game looks for the pack when it starts. Settings > Graphics >
HD textures turns it on and off. A 4K pack uses more video memory than
a 1080p pack. Updating leaves the Textures folder in place.

2026 music
OcarinaQuest can play the music of the 2026 Ocarina of Time in place of
the 3DS music. You need its .bwav files, extracted from your own copy of
that game. No music is included. After installing, create a folder named
Music beside OcarinaQuest-VR.exe and copy the files into it with their
original names. The game looks for them when it starts. Settings > Sound >
2026 music turns them on and off. A piece without its files keeps the 3DS
music. Updating leaves the Music folder in place.

3D models
Fences, ladders, railings, bars and vines are 3D models built from your
own game while you play. Settings > Graphics > 3D models turns them on
and off. They also work with HD texture packs.

US files can be identified but cannot be installed. The Windows wizard
can check a connected Quest. Use OcarinaQuest-Quest.apk on the headset
to install and select the game there.

OcarinaQuest contributors / TriAevum contributors
Fonts by Mozilla Foundation and Telefonica S.A. See LICENSES.
