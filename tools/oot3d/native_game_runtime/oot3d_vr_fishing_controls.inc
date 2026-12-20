void FishingControls(Oot3dNativeGame::NativeA32InputFrame& frame,
                     const Fast::Vr::ControllerState& controls, uint32_t held) {
    using namespace Fishing;
    const int hand = Fast::Vr::DominantHand();
    Fast::Vr::HandSample rod, crank;
    Commands command;
    auto& f = session;
    if (Fast::Vr::LatestHand(hand, &rod) && rod.Valid) {
        const auto point = [](const float p[3]) { return Point{p[0], p[1], p[2]}; };
        const auto axis = [&](float x, float y, float z) {
            const float local[3] = {x, y, z};
            float rotated[3];
            Fast::Vr::Rotate(rod.Grip.Orientation, local, rotated);
            return point(rotated);
        };
        Sample s;
        s.time = rod.Time;
        s.left = hand == Fast::Vr::kLeftHand;
        s.reverse = Fast::Vr::CurrentSettings().FishingReverseReel;
        s.trigger = s.left ? controls.LeftTrigger : controls.RightTrigger;
        s.grip = s.left ? controls.RightGrip : controls.LeftGrip;
        s.rod = point(rod.Grip.Position);
        s.right = axis(1, 0, 0);
        s.up = axis(0, 1, 0);
        s.forward = axis(0, 0, -1);
        s.crankValid = Fast::Vr::LatestHand(1 - hand, &crank) && crank.Valid &&
                       std::abs(rod.Time - crank.Time) < 0.04;
        if (s.crankValid) s.crank = point(crank.Grip.Position);
        // A player using buttons can lift with the left stick while reeling.
        // Read actual A and stick here, before either gesture is applied below.
        const float back = -static_cast<float>(frame.Hid.CirclePadY) / ThreeDsRecomp::Input::kNativeStickMaximum;
        f.buttonLift = f.phase == 4 && f.hooked && (held & Fast::Vr::kControllerA)
            ? std::clamp((back - 0.25F) / 0.70F, 0.0F, 1.0F) : 0.0F;
        const bool supported = f.gestures.braced;
        const auto old = f.gestures.output;
        command = f.gestures.Step(s, f.phase, f.hooked, f.ready);
        if (!supported && f.gestures.braced) Fast::Vr::HapticPulse(1 - hand, 0.20F);
        if (command.cast && !old.cast) Fast::Vr::HapticPulse(hand, 0.25F);
        if (command.reel && (!old.reel || (command.fast && !old.fast)))
            Fast::Vr::HapticPulse(1 - hand, command.fast ? 0.25F : 0.15F);
    } else {
        Interrupt();
    }

    // Preserve real inputs, including an intentional A strike. A continued
    // wind cannot set the hook. Only a fresh lift sends a downward pad pull.
    Press(frame, Button::A, (held & Fast::Vr::kControllerA) || command.reel);
    Press(frame, Button::B, (held & Fast::Vr::kControllerB) || command.cast || command.twitch);
    Press(frame, Button::R, (held & Fast::Vr::kControllerX) || command.fast);
    Press(frame, Button::L, (held & Fast::Vr::kControllerY) != 0U);
    if (command.pull && frame.Hid.CirclePadY == 0)
        frame.Hid.CirclePadY = -ThreeDsRecomp::Input::kNativeStickMaximum;
}
