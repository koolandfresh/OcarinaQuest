<p align="center">
  <img src="screenshots/banner.webp" width="100%" alt="OcarinaQuest banner">
</p>

<h1 align="center">OcarinaQuest</h1>

<p align="center">
  <strong>The Legend of Zelda: Ocarina of Time 3D in first-person VR</strong><br>
  Meta Quest standalone &nbsp; · &nbsp; Windows PCVR via OpenXR
</p>

<p align="center">
  <a href="https://github.com/koolandfresh/OcarinaQuest/releases/latest">Latest release</a> &nbsp; · &nbsp;
  <a href="#before-you-start">Requirements</a> &nbsp; · &nbsp;
  <a href="#quest-3">Quest setup</a> &nbsp; · &nbsp;
  <a href="#windows-pcvr">PCVR setup</a> &nbsp; · &nbsp;
  <a href="#the-2026-soundtrack">2026 soundtrack</a> &nbsp; · &nbsp;
  <a href="#controls">Controls</a> &nbsp; · &nbsp;
  <a href="#randomizer">Randomizer</a>
</p>

<p align="center">
  <img src="screenshots/menu-map.webp" width="49%" alt="The VR menu's dungeon map in the Fire Temple">
  <img src="screenshots/menu-settings.webp" width="49%" alt="The VR menu's graphics settings in Hyrule Field">
  <img src="screenshots/VirtualDesktop.Android-20261227-184137.jpg" width="49%" alt="Refined text displays and HD textures">
  <img src="screenshots/quest-3d-vines.webp" width="49%" alt="3D Vines in Forest Temple">
</p>

OcarinaQuest is an unofficial VR adaptation of *Ocarina of Time 3D*. The key word is adaptation - this has been carefully developed to ensure a fantastic VR experience. This means there are slight changes from the original game to suit VR while ensuring the original gameplay is respected and adhered to.

**You’ll need your own copy of the Nintendo 3DS game.** OcarinaQuest does not include the game or download it for you. This repo contains no code from the game. I've completed the game on my Quest 3 both in normal and Master Quest, with extensive testing on PCVR.

This VR conversion pushes the Quest 3 to the max, and relies on Vulkan 1.2, which the **Quest 2 and Quest Pro do not support**. Therefore, the APK standalone will **only work on the Quest 3 and the Quest 3S**. For the Quest 2, I recommend my Windows PCVR version.

I heavily recommended using a usb c power bank while playing.

Please note - I do not use discord or social media. I have a reddit account for my projects under the same username as here and a few promo vids on my corresponding youtube. Nothing else. Getting too old for that stuff.

## Features

- **Ocarina of Time in full VR.** A VR port that's designed carefully for the best possible experience, using the updated 3DS version rather than the comparatively dated N64 original.

- **The 2026 soundtrack** - play the music of the 2026 Ocarina of Time from your own copy of its files, on both Quest 3 and PCVR. It follows the time of day and builds as you climb Ganon's Tower. [Watch the preview](https://youtu.be/MKH4Ns7iSCo)

- **120hz** on the Quest 3 and PCVR. On the Quest 3, the game draws up to 60 frames a second and Meta's SpaceWarp generates the rest.

- **Fully explorable market/town** The town/market in both eras is now in full first person view, with adjustments made to finish incomplete buildings. The temple of time courtyard/market is now seamless. On the Quest 3 version, I've had to move some NPCs to the back alley and drawbridge area to reduce the hit on framerate. On PCVR, everyone is in their original spots in the Market. The Castle Courtyard stealth area is now also in first person.

- **3D fences, ladders and vines** - the original's flat scenery now has real depth when you walk up to it, on both Quest 3 and PCVR. You can switch it off in the menu.

- **Adjusted combat for VR** (shield parry, blocking, auto-turn lock-on)

- **Original or expanded content** - each new game asks whether you want the added enemies and the Cave of Trials. You can change your mind in the menu at any time, separately for each save.

- **Enemies in adult era Hyrule Field**, like in the 2026 remake. I've always been irritated by being told the world is full of monsters after 7 years, when you only encounter Poe enemies in the field. Not any more!

- **Proper throwing of objects** - want to lob pots at enemies, or throw bombs as far as you can? Yes, you can destroy all the pottery as you've never done so before.

- **Rewritten text in all languages for new controls** - all text referring to 3DS controls has been rewritten for the new VR controls. Choose any language in your copy of the game under **Settings > Gameplay > Language**. Menus are currently English only.

- **Dialogue made for VR** - what people say appears in a bubble beside them. The letters are redrawn to stay sharp at the size you see them in a headset, along with the text on signs and in the menus.

- **Master Quest**, complete with a mirrored world, accessible from the start

- **New areas...and new enemies!** There's a suspicious golden gauntlet boulder in Hyrule Field now, what could be under it?!

- **Randomizer** Fully featured - everything included from the N64 one.

- **High Resolution Texture Packs** - on both Quest 3 and PCVR

-  **3D binaural surround sound** 

- **All weapons fully implemented into VR**, such as real bow and slingshot motions. Icons beside the bow show which magic arrow you have picked, and Link holds the crystal of the spell you have chosen

- **Motion based climbing** - you can manually climb vines and ladders using the VR controllers (or walk towards it and keep walking to climb with the analog stick)

- **Link's body and arms** - look down and see all of Link, if you want to. Each has its own switch in the menu, and both are off by default.

- **Brand new menus designed for VR** and two item selection wheels (one for gear, one for weapons, per age)

- **VR Gestures**  Draw the sword and bow/slingshot (draw from behind your shoulders), change boots (touch your boots and press both triggers) and use the ocarina (raise the controller to near your mouth and press trigger) without using menus. 

## The 2026 soundtrack

From version 1.4.0, OcarinaQuest can play the music of the 2026 Ocarina of Time in place of the 3DS music, on Quest 3 and Windows PCVR. It plays the 2026 game's own `.bwav` files exactly as they are, with no conversions, re-recordings or fan versions.

**The music files have to be extracted from your own copy of the 2026 game.** OcarinaQuest does not include them or download them for you, and I won't help you find them.

[![Preview of the 2026 soundtrack in OcarinaQuest](https://img.youtube.com/vi/MKH4Ns7iSCo/hqdefault.jpg)](https://youtu.be/MKH4Ns7iSCo)

**[Watch the soundtrack preview on YouTube](https://youtu.be/MKH4Ns7iSCo)**

All 85 pieces of music in the 3DS game have a counterpart, from the title screen to the credits. The new soundtrack is made of many short parts, which OcarinaQuest puts together as you play:

- **The time of day.** The music changes as the day does:

  | Area | Morning | Day | Evening | Night |
  |---|:---:|:---:|:---:|:---:|
  | Kakariko Village | ✓ | ✓ | ✓ | ✓ |
  | Kokiri Forest | ✓ | ✓ | ✓ | ✓ |
  | Gerudo Valley and Gerudo's Fortress | ✓ | ✓ | ✓ | ✓ |
  | The Market | ✓ | ✓ | ✓ | |

  Kakariko, Kokiri Forest and the Gerudo areas are silent at night on the 3DS. Here they have their own night music. Lon Lon Ranch also has its own opening in the morning.
- **Ganon's Tower.** The organ and the orchestra have a separate part for each stage of the climb. The music builds as you go up and thins out again if you go back down.
- **Malon's song.** Walk up to her at Lon Lon Ranch and her voice takes over the tune from the instruments.
- **Link's age and the place.** Shops, Zora's Domain, the Temple of Time and others play the version made for that shop, or for Link as a child or an adult.

### Adding the music

The files the game uses take up about 600 MB. Keep their original names. If you're not sure which ones you need, copy them all: the game ignores the rest.

**Windows PCVR:** put the `.bwav` files in a folder named `Music` next to `OcarinaQuest-VR.exe`, then restart the game.

**Quest 3:**

1. Start the game once, then close it.
2. Connect the headset with a USB cable, and allow file access when the headset asks.
3. On your computer, open the headset's storage and go to `Android/data/org.ocarinaquest.release/files`.
4. Make a folder there named `Music` and copy the `.bwav` files into it.
5. Start the game again.

The new music plays by itself once the files are there. Turn it on or off under **Settings > Sound > 2026 music**. Any piece without its files plays the 3DS music instead.

## Original or expanded content

From version 1.3, starting a new game asks which content you want. **Original Content** has no added enemies or areas. **Expanded Content** adds the new enemies and the Cave of Trials to Hyrule Field.

![The Game Content question when starting a new game](screenshots/new-game-content.webp)

You can change both later under **Settings > Gameplay > World**, where you can also make King Zora move aside faster. Each save keeps its own choices, and saves from earlier versions start with both turned on.

![The new World options in the settings menu](screenshots/world-options.webp)

## HD texture packs

You can use your own HD texture pack on Windows PCVR from version 1.1, and on Quest 3 from version 1.3.8. It needs to be in the Azahar (Citra) custom texture format. No texture pack is included. Turn it on or off under **Settings > Graphics > HD textures**.

**Windows PCVR:** put the pack in a folder named `Textures` next to `OcarinaQuest-VR.exe`, then restart the game.

**Quest 3:**

1. Start the game once, then close it.
2. Unpack the texture pack on your computer.
3. Connect the headset with a USB cable, and allow file access when the headset asks.
4. On your computer, open the headset's storage and go to `Android/data/org.ocarinaquest.release/files`.
5. Make a folder there named `Textures` and copy the pack into it.
6. Start the game again.

You don't need to shrink a large pack for the Quest 3. The game reduces its pictures to fit the headset's memory as it loads them, but the pack still takes up its full size in storage. Use the USB cable, as the game can't read folders that were copied over with adb.

The screenshots below were taken on PCVR with a texture pack loaded.

| | |
|---|---|
| ![Ganon's Tower with an HD texture pack](screenshots/hd-textures-ganons-tower.webp) | ![Hyrule Field with an HD texture pack and grass](screenshots/hd-textures-hyrule-field.webp) |
| ![The Hookshot in a dungeon with an HD texture pack](screenshots/hd-textures-hookshot.webp) | ![Stalfos in a dungeon with an HD texture pack](screenshots/hd-textures-stalfos.webp) |

## 3D scenery

The original game draws its fences, ladders, railings, bars and vines as flat pictures. On a small screen you hardly notice, but in VR you see depth with both eyes and can lean in close, so they look like painted card. OcarinaQuest shows them as 3D models, built from your own copy of the game: on Windows PCVR from version 1.2, and on Quest 3 from version 1.3.10. They also work with HD texture packs. Turn them on or off under **Settings > Graphics > 3D models**.

Some objects are still flat, such as Hyrule Castle's gate. The plan is to turn more of them into 3D models in future updates.

These comparison screenshots were taken on PCVR without a texture pack.

| 3D models off | 3D models on |
|---|---|
| ![Castle Courtyard ivy, flat](screenshots/3d-models-ivy-off.webp) | ![Castle Courtyard ivy, in 3D](screenshots/3d-models-ivy-on.webp) |
| ![Castle Courtyard railing, flat](screenshots/3d-models-railing-off.webp) | ![Castle Courtyard railing, in 3D](screenshots/3d-models-railing-on.webp) |

The Forest Temple with an HD texture pack:

![Vines in the Forest Temple in 3D, with an HD texture pack](screenshots/3d-models-forest-temple.webp)

On Quest 3, with an HD texture pack:

| | |
|---|---|
| ![Hanging vines in the Forest Temple in 3D on Quest 3](screenshots/quest-3d-vines.webp) | ![The ladder at the Lake Hylia laboratory in 3D on Quest 3](screenshots/quest-3d-ladder.webp) |
| ![A barbed-wire fence in Hyrule Field in 3D on Quest 3](screenshots/quest-3d-fence.webp) | |

## Your chosen spell in Link's hand

On the 3DS, the touch screen always shows which items are on your buttons. In VR you pick them from a wheel that closes again, so your hands have to show what is selected. You can see the bow, a bomb or a bottle, but a spell left Link's hand empty. As a spell stays selected after you cast it, it was easy to forget and spend more magic on a second cast by accident.

From version 1.3.10, Link holds the crystal of Din's Fire, Farore's Wind or Nayru's Love for as long as that spell is selected.

If you can see the crystal, your sword hand's trigger casts the spell. Tap the grip to put it away.

![The crystals of the three spells in Link's hand, on PCVR](screenshots/spell-crystals.webp)

## The town on PCVR

Version 1.2 also improves the first-person town on PCVR. From the drawbridge you now see the real Hyrule Field in both eras, with grass if you have **Grass** turned on. Version 1.3 puts the blue stall, its crowd and the two dancing men back in the Market square.

| Version 1.1 | Version 1.2 |
|---|---|
| ![Hyrule Field from the drawbridge in version 1.1](screenshots/town-hyrule-field-before.webp) | ![Hyrule Field from the drawbridge in version 1.2](screenshots/town-hyrule-field-after.webp) |
| ![The corner by the Bombchu Bowling Alley in version 1.1](screenshots/town-bowling-alley-before.webp) | ![The corner by the Bombchu Bowling Alley in version 1.2](screenshots/town-bowling-alley-after.webp) |

| Version 1.2 | Version 1.3 |
|---|---|
| ![The Market square in version 1.2](screenshots/market-dancers-before.webp) | ![The Market square with the dancing men in version 1.3](screenshots/market-dancers-after.webp) |
| ![The Market's north side in version 1.2, with a bench](screenshots/market-stall-before.webp) | ![The blue stall back in the Market in version 1.3](screenshots/market-stall-after.webp) |

## The town on Quest 3

From version 1.3, the Quest 3 version has most of the town improvements made for PCVR: finished houses, missing window shutters, and tidier stalls and crates. The blue stall and the pairs of townspeople stay out of the square, to keep the framerate up.

| Version 1.0 | Version 1.3 |
|---|---|
| ![The north street on Quest in version 1.0](screenshots/quest-town-north-street-before.webp) | ![The north street on Quest in version 1.3](screenshots/quest-town-north-street-after.webp) |

From version 1.3.10, you also see the real Hyrule Field from the drawbridge, in both eras. It used to be a flat picture, which works on a screen but shows its lack of depth in VR when you walk up to the gate. These pictures were taken on a Quest 3 with an HD texture pack.

| Child Link | Adult Link |
|---|---|
| ![Hyrule Field from the drawbridge on Quest 3](screenshots/quest-hyrule-field-child.webp) | ![Hyrule Field from the town gate on Quest 3](screenshots/quest-hyrule-field-adult.webp) |

## Notes on VR implementation

With regards to gameplay, the main issue I had was that many gameplay elements in Ocarina of Time simply do not translate as they are to VR. Therefore I've made the following changes:

- Spinning in VR is not nice. The charge spin is now a charge attack - you attack while the sword is charged for extra damage.

- The biggoron sword and megaton hammer need a reason for requiring two hands. The reason I've settled on is that...they're heavy. They're harder to use with one hand, but stable with two hands gripping. 

- The same logic as above goes for the Hylian Shield as a child. We can't have it function the same way it does in the original, so instead I've made it slow you down when being used, and the sword is unusable at the same time. The result is it has the same use as expected, adapted for VR.

- Link's feet are always visible. This is a deliberate design choice, and is not optional. Firstly, the game relies on you knowing precisely where you are on platforms, especially thin ones. And so you should - otherwise you do not have a good time in the Fire Temple. Secondly, you need to see what boots are equipped. The 3DS version also has built in change animations.

- From version 1.4.0, you can also show Link's body and arms. **Show Link's body** and **Show Link's arms** are under **Settings > Movement**, and you can use either one or both. They are off by default, because no headset knows where your elbows and hips are, so the game has to work out their position from your head and hands.

## Before you start

Use an **unmodified, decrypted European copy** of *Ocarina of Time 3D*. Both installers accept either of these inputs.

- A `.3ds` or `.cci` cartridge image.
- A folder containing `code.bin`, `exheader.bin` and `romfs.bin` together.

The installer verifies your game before setup. Encrypted images, other regions, modified copies and `.cia` packages are unsupported.

| | Quest 3 | Windows PCVR |
|---|---|---|
| Package | `OcarinaQuest-Quest.apk` | `OcarinaQuest-PCVR.zip` |
| Hardware | Meta Quest 3 and Touch controllers | VR-ready Windows x64 PC, OpenXR headset and tracked controllers |
| Free space | At least 4 GiB after installing the APK, plus room for saves and cache | At least 5 GiB on the destination drive |

## Quest 3

The standalone installer runs on the headset.

1. Sideload `OcarinaQuest-Quest.apk` onto your Quest 3. Put your game file somewhere the headset’s file picker can access, such as **Downloads**.
2. Open **OcarinaQuest**. Select **Choose file** for a cartridge image or **Choose folder** for the three extracted files.
3. Wait for verification and setup to finish. 
4. Your game is then compiled on the headset, from your own copy. This happens once and takes about 40 minutes. Put the headset on charge. You can take it off.
5. Select **Play in VR**. The game will compile shaders on first boot - this will take a few minutes on first launch but will only take seconds in subsequent launches.

## Windows PCVR

1. Connect your headset and set your preferred headset software as the active **OpenXR runtime**.
2. Extract the entire ZIP into a folder. Keep `oq-verify.exe` and the `LICENSES` folder beside `OcarinaQuest Installer.exe`.
3. Run **OcarinaQuest Installer.exe**, select **PC VR** and choose your game file or extracted folder.
4. Review the system checks, choose an empty destination folder and select **Install PC VR**.
5. Launch **OcarinaQuest-VR.exe** from the installed game folder. The default location is `%LOCALAPPDATA%\OcarinaQuest\PCVR`.

The installer includes the .NET Desktop Runtime and compiles the game module locally. Allow several minutes for the first installation and graphics preparation. You can launch the game directly after that.

## Controls

On the file select screen, open **Options** and choose your **Sword hand**. The shoulder gestures, grips, triggers and wheel positions follow that choice. The sticks and face buttons keep their usual functions.

| Action | Control |
|---|---|
| Walk and turn | Move with the left stick. Turn with the right stick. |
| Recentre the view | Click the left stick. |
| Talk, open or interact | Press **A** when prompted. |
| Draw or put away the sword | Reach behind your sword shoulder. Squeeze the grip to draw or the trigger to sheathe. |
| Attack | Swing or thrust. Hold the sword trigger before swinging to charge a strike. |
| Block | Hold the opposite grip and move the shield into the path of the attack. |
| Lock on or release | Tap **B**, targeting settings in the menu. |
| Use the bow | Pull the trigger behind your shield shoulder. Use your sword hand’s trigger to grab the string, draw and release. |
| Change arrows | With the bowstring drawn, press your sword hand’s grip. The icons beside the bow show your choice. |
| Select an item | Hold the sword-hand grip, move to an item on the wheel and release. Tap the grip to put it away. |
| Cast a spell | Choose it on the item wheel, then pull your sword hand's trigger. Link holds the spell's crystal while it is ready. |
| Change gear | Hold **Y**, point your shield hand at the gear you want and release **Y**. |
| Play the Ocarina | Pull the shield-hand trigger near your mouth. Use either stick’s four directions and **A** for the five notes. |
| Pause | Press **Menu**, then choose **How to play** for the full controls guide. On PC, the default for pause/menu is pressing both sticks in at once, due to conflicts with the menu button and Virtual Desktop (there is a toggle option regardless) |

**If you play left-handed**, hold the left grip for the item wheel and the right grip for your shield. **Y** still opens the gear wheel.

## Randomizer

Select an empty save slot and choose **Randomizer** on the **Choose Your Adventure** screen. Use **Settings** to customise starting age, items, entrances, enemies and exclusions. Enter a seed or select **Roll seed**.

To play the same adventure as a friend, send them your **share code**. It includes the seed and settings. Choose **Enter code** to load one, or **Settings Presets** to save your own rules for future runs. Use the same OcarinaQuest version and quest layout.

## Updates and saves

- **Quest 3** — Install the newer APK over the existing app. Uninstalling can erase local saves and settings. Use **Verify files** to check an installation or **Replace** to import the game again while keeping your progress. After updating from version 1.3.1 or earlier, choose **Compile game** once.
- **Windows PCVR** — Close the game. Open the new installer, select **Choose folder** and point it to the installed folder containing `OcarinaQuest.install.json`. Choose **Update PC VR**. Keep the receipt file in place.

Back up your saves before changing devices or removing an installation.

## Troubleshooting

| Problem | What to check |
|---|---|
| The installer rejects my game | Check the region and file format. For a folder import, select the folder directly containing all three files. |
| PCVR cannot find my headset | Start your headset software, check the active OpenXR runtime and relaunch the game. |
| The view is off-centre | Face forward in your usual playing position and click the left stick. |
| Windows setup reports modified files | Keep the existing installation intact and choose a separate empty folder for a clean install. |
| The 2026 music does not play | Check that the `.bwav` files are in the `Music` folder with their original names, then restart the game. **2026 music** can only be switched on in **Settings > Sound** when the game has found them. |

If you report a problem, include the OcarinaQuest version, headset, area, quest mode and steps to reproduce it. For a randomizer issue, include your share code. Please keep game files and personal data out of reports.

## AI Disclaimer

AI was used in the development of this mod. If it had not been then it would not exist. 

## Source and credits

Put together by myself - Rich (koolandfresh), situated at the decent enough Bournemouth coast. I first got Ocarina of Time in December 1998 after a couple years of following previews in N64 Magazine. Blew me away. Being able to put together a VR version the way I, a designer, deemed best was great fun. Never thought I'd be able to play Ocarina of Time in VR like this, 90s me would have told me to sod off if I said it were possible.

I've been working on romhacks and such projects since the days of Nesticle in the late 90s, this is just the latest.

See [Building OcarinaQuest](BUILDING.md) for the toolchains, inputs and build steps for both platforms.

OcarinaQuest builds on [TriAevum](NOTICE) and the work of its contributors. The OcarinaQuest modifications are available under the [GNU GPL version 3 or later](LICENSE). See [licence scope](LICENSE_SCOPE.md) and [third-party notices](THIRD_PARTY_NOTICES.md) for component licences and credits.

OcarinaQuest is an independent fan project. It is unaffiliated with Nintendo and Meta. The Legend of Zelda and its associated characters and trademarks belong to Nintendo.
