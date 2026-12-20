#pragma once

// Development only. The Developer tab has one size slider per carried object.
// Each is a share of the game's own size (1.0 = the game's size, down to 0.2), applied while the thing is held and in
// the flight that follows (oot3d_vr_combat.cpp HeldShrink). Kept in vr_test_sizes.cfg next to vr.cfg, never in
// vr.cfg. Set OOT3D_VR_TESTING_TAB to 0 to remove the size overrides and their file.
#ifndef OOT3D_VR_TESTING_TAB
#define OOT3D_VR_TESTING_TAB 1
#endif

// Release builds can hide the entire Developer page independently of runtime tuning.
#ifndef OOT3D_VR_DEVELOPER_TAB
#define OOT3D_VR_DEVELOPER_TAB OOT3D_VR_TESTING_TAB
#endif

#if OOT3D_VR_TESTING_TAB
namespace Oot3dA32Window {

enum class VrTestSizeKind : int {
    SmallRock,
    BigBoulder,
    Bush,
    Pot,
    Crate,
    Cucco,
    Bomb,
    Bombchu,
    BombFlowerBomb,
    // Princess Ruto's two-hand carry, not sizes: metres further out than the hands (0 .. 0.6), metres kept clear of
    // the line down from the eyes (0.1 .. 0.6), and where the hands hold her, a share of her height from her feet (0 .. 1)
    RutoAhead,
    RutoClear,
    RutoSeat,
    Count
};

// The share set for a kind; `isDefault`: none set, so the size is the one before the page (an explosive at 0.85, a
// rock, bush, pot or crate at the hand-held size, a big boulder or a cucco at the game's size).
float VrTestSize(VrTestSizeKind kind, bool* isDefault = nullptr);
// The default's share, as the slider shows it: for a rock, bush, pot or crate the hand-held size over its model at
// the game's usual scale.
float VrTestSizeDefault(VrTestSizeKind kind);
// Sets a kind's value (a size clamped to 0.2 .. 1.0, Ruto's to their own ranges) at once and saves the file; `toDefault` clears it. False: not saved.
bool SetVrTestSize(VrTestSizeKind kind, float share, bool toDefault);

} // namespace Oot3dA32Window
#endif
