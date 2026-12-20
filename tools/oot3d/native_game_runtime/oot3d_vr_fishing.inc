// First-person rod input requires a paid fishing session and the fishing pole.
// Native owner and lure state are read here once per game update. The guest
// owns fees, aim restrictions, launch, tip, line, bite, fights and rewards.
void UpdateFishing(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    auto& f = Fishing::session;
    uint32_t play = 0, player = 0, update = 0, draw = 0, age = 0;
    uint8_t kind = 0, held = 0, rod = 0, hooked = 0;
    uint16_t scene = 0, id = 0, paid = 0, phase = 0, state = 0;
    // The game's catch enters a cutscene. Keep recognising the same paid
    // pole across that presentation, but yield every fishing input until play.
    const bool rental = (firstPerson || f.preserveRod) && f.owner &&
        memory.Read32(0x005043E0U, &play) && play && play == f.play &&
        memory.Read8(play + 0x100U, &kind) && kind == 3U &&
        memory.Read16(play + 0x104U, &scene) && scene == 0x49U &&
        memory.Read16(f.owner, &id) && id == 0xFEU &&
        memory.Read32(f.owner + 0x13CU, &update) && update == 0x003B5AE0U &&
        memory.Read32(f.owner + 0x140U, &draw) && draw == 0x003B5290U &&
        memory.Read32(play + kPlayPlayer, &player) && player &&
        memory.Read8(player + kPlayerHeldItemAction, &held) && held == 2U &&
        memory.Read16(0x0053145CU, &paid) && paid != 0U &&
        memory.Read8(0x0053142EU, &rod) && rod != 0U &&
        memory.Read16(0x0053144AU, &phase) && phase <= 5 &&
        memory.Read8(0x00531446U, &hooked) &&
        memory.Read16(player + 0x2248U, &state) && memory.Read32(kSaveLinkAge, &age);
    const bool active = rental && firstPerson && phase <= 4;
    f.preserveRod = active || (rental && f.preserveRod && f.player == player && f.child == (age != 0));
    if (f.active && (!active || f.player != player || f.child != (age != 0))) Fishing::Interrupt();
    // Echo only the game's bite indication, once. No queued strike, aiming or timing changes.
    uint16_t bite = 0;
    if (active && f.active && f.phase == 3 && phase == 4 && !hooked && f.gestures.valid &&
        memory.Read16(0x00531468U, &bite) && bite != 0U)
        Fast::Vr::HapticPulse(Fast::Vr::DominantHand(), 0.45F, 0.055F);
    f.active = active;
    f.player = player;
    f.child = age != 0;
    f.phase = phase;
    f.hooked = hooked != 0;
    f.ready = state == 0;
}
