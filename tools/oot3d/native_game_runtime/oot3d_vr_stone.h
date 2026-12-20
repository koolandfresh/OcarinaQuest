#pragma once

// VR's pause panel in the file select's stone: higher-resolution marble stones made at start in the file
// select's colours - veined, a chamfered bevel lit from the top left, an inlaid line - and the 3DS backdrop
// (menu/<language>/common_bg01.ctxb: the triforce, the crest, the vine panels) read from the game's own files.
// Each is a host picture the UI renderer answers by name (RegisterHostUiTexture).

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace Oot3dA32Window {

enum class VrStone : uint8_t {
    Blue, Red, Green, Amber, Cream, Violet,
    // the Boss Challenge's plaques, in its order (each boss plaque's colours; Twinrova fire into ice, the Gauntlet's
    // inlay a rainbow)
    Gohma, KingDodongo, Barinade, PhantomGanon, Volvagia, Morpha, BongoBongo, Twinrova, Gauntlet,
    Grey,   // the new game pages' slab
    Count
};
inline constexpr VrStone kVrBossStones[9] = {VrStone::Gohma, VrStone::KingDodongo, VrStone::Barinade,
                                             VrStone::PhantomGanon, VrStone::Volvagia, VrStone::Morpha,
                                             VrStone::BongoBongo, VrStone::Twinrova, VrStone::Gauntlet};
// The Boss Challenge's pictures from the game's files: each boss's portrait (misc/boss_*.ctxb, 1024 x 256 holding
// two 400 x 240 views - the left used) and its parts (misc/<region>/<language>/challenge00.ctxb, 512 x 256: the
// "CHALLENGE CLEARED!" banner at 208,118 296x40, "CHALLENGE FAILED" 218,164 276x38, "NEW RECORD!" 384,0 104x54)
const char *VrBossPortrait(int entry);   // 0..8, the Gauntlet's 8; null when it was not read
inline constexpr const char *kVrBossParts = "triaevum/host/boss/challenge";
bool VrBossPartsLoaded();

// A stone's picture: its name, size and the width of its edge (9-slice: corners kept, edges stretched one way,
// the middle both)
struct VrStoneTexture {
    const char *Name;
    uint32_t Width, Height;
    float Slice;   // pixels
};
const VrStoneTexture &VrStoneTextureOf(VrStone stone);
// The backdrop: its name and the picture's part (320 x 240 of the texture's Width x Height)
inline constexpr const char *kVrStoneBackdrop = "triaevum/host/stone/backdrop";
bool VrStoneBackdrop(uint32_t *width, uint32_t *height);

// A dungeon map's floor (/menu/map/<dungeon>/<stem>.ctxb, the stem as the game's path names it, e.g.
// "bmori_kaisou_f1"): an atlas of the floor's room pieces, grey with a dark outline. Its name and size; null when
// the stem is not one of the 34 or was not read.
const char *VrDungeonFloorTexture(std::string_view stem, uint32_t *width, uint32_t *height);

// The file select's own parts (menu/<language>/menu_file_select_parts00.ctxb, 512 x 256): the spiritual stones' and
// medallions' icons (14 x 14 at x 0, 16, ... 128, y 0), the hearts (10 x 10 at x 0, 12, ... 48: y 44 full to empty
// in quarters, y 32 the same with the Double Defense border) and the file numbers (20 x 20 at x 152, 176, 200, y 0)
inline constexpr const char *kVrFileSelectParts = "triaevum/host/fsel/parts";
bool VrFileSelectPartsLoaded();
// The title's version cards' atlas (misc/<region>/<language>/ura.ctxb, 512 x 256 RGBA, rows from the top): the
// normal card at (8, 8), Master Quest's at (160, 8), each 138 x 184. Null until read.
const std::vector<uint8_t> *VrVersionCardsAtlas();

// Once at start: the stones made, the backdrop decoded from the RomFS image (as DetectGameLanguages reads it)
void BuildVrStoneTextures(const std::filesystem::path &romfs, uint64_t offset, uint64_t size);
// The stones made and registered (BuildVrStoneTextures has run)
bool VrStonesReady();

} // namespace Oot3dA32Window
