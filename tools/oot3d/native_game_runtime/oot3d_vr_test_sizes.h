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

// The share set for a kind; `isDefault`: none set, so the kind's default (VrTestSizeDefault) is returned.
float VrTestSize(VrTestSizeKind kind, bool* isDefault = nullptr);
// A kind's default: the sizes chosen in play on the Developer page (a small rock 0.70, a big boulder 0.75, a bush 0.50,
// a pot 0.45, a crate 0.50, a cucco 0.85, an explosive 0.85; Ruto 0 m ahead, 0.19 m clear, held at 0.10 of her height).
float VrTestSizeDefault(VrTestSizeKind kind);
// Sets a kind's value (a size clamped to 0.2 .. 1.0, Ruto's to their own ranges) at once and saves the file; `toDefault` clears it. False: not saved.
bool SetVrTestSize(VrTestSizeKind kind, float share, bool toDefault);

} // namespace Oot3dA32Window
#endif
