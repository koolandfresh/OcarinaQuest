# OcarinaQuest release candidate source

Use the [build guide](BUILDING.md) for toolchains, build steps and private input requirements.

- `OcarinaQuest-source.zip` contains the tracked source for the shared runtime, VR modifications and both installers.
- `OcarinaQuest-Quest.apk` contains the standalone Quest installer and runtime. See [Quest setup and build notes](quest-standalone/launcher/README.md).
- `OcarinaQuest-PCVR.zip` contains the Windows installer, verifier and notices. See [PCVR setup and build notes](tools/ocarinaquest_installer/README.md).
- `SHA256SUMS.txt` identifies matching files. The Git archive ZIP comment records the source revision.

Players supply their own game data. The Windows cartridge importer builds the native game module locally from the verified game using the bundled offline toolchain.
The Windows package includes notices under `Notices/`. The Quest package includes them under `assets/`.

## Build inputs and limitations

Both full builds use a separate VR data pack for town scenes, animations, graphics and shader inputs. The town recipes reference the player's verified RomFS for matching native textures.
The source archive omits game dumps, player data, signing material and
recorded playthrough data. The device build generates its metadata from
the builder's private game input and needs no captured Quest shader seed.
The separate seeded build additionally depends on a local shader
corpus, lighting supplement and Quest recording. It cannot be reproduced
from the source archive alone. Both builds require the native toolchains
and dependencies described in the build guide.

See [NOTICE](NOTICE), [LICENSE](LICENSE), [license scope](LICENSE_SCOPE.md) and
[third-party notices](THIRD_PARTY_NOTICES.md) for attribution and component licenses.
