#pragma once

// VR mode (OpenXR headsets): the head pose the game's camera follows and the field of view the
// renderer draws with. The OpenXR session itself lives in the Vulkan backend
// (src/fast/backends/gfx_vulkan_openxr.cpp); this header is what the title adapter and the
// renderer share.
//
// Turned on with --vr or TRIAEVUM_VR=1. TRIAEVUM_VR_FAKE=1 runs the same camera and projection
// path without a headset or runtime: a slowly turning "head" and a fixed field of view, so a
// flat window shows what the headset would get.
//
// Spaces: OpenXR's LOCAL reference space (x right, y up, -z forward, metres). The game's camera
// basis is mapped onto it each frame, so a head at rest looks where the game's camera looks.

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace Fast::Vr {

struct DialoguePage;      // vr_dialogue.h
struct DialogueSpeaker;

struct Pose {
    float Orientation[4] = {0.0F, 0.0F, 0.0F, 1.0F};   // x, y, z, w
    float Position[3] = {0.0F, 0.0F, 0.0F};            // metres
};

// Half-angles of a view's frustum, radians: left and down are negative.
struct Fov {
    float Left = 0.0F, Right = 0.0F, Up = 0.0F, Down = 0.0F;
};

struct HeadState {
    Pose Head;                 // between the eyes
    Fov Eyes[2];               // each eye's field of view
    int64_t DisplayTime = 0;   // OpenXR time the pose was predicted for (0: fake)
    uint64_t Serial = 0;       // increases with every located pose
    bool Valid = false;
};

// First person's hand as a game frame drew it (the title adapter): its bone placed at a controller from
// the grip pose that frame took, so that each picture can move it on to where the controller is as the
// picture is drawn (late hands: RenderHandMotion).
struct DrawnHand {
    bool Valid = false;           // placed from its controller's pose alone (nothing else holding it)
    int Controller = 0;
    float Orientation[4] = {0.0F, 0.0F, 0.0F, 1.0F};   // the grip's turn the frame took (LOCAL)
    float Origin[3] = {};         // the hand bone's origin from it (LOCAL, metres)
    float Offset[3] = {};         // that origin in the grip's own frame (metres)
    float Pivot[3] = {};          // that origin as the frame's draws have it (the game camera's view, game units)
    double Time = 0.0;            // the grip sample's time (HandSample::Time)
    int Steadied = 0;             // the title steadied that grip for aiming (the item aimed; 0: not): each picture's
                                  // grip goes through its filter too (SetLateGripFilter)
};

// Two things in the two hands that must not pass through each other as each picture re-poses the hands (the sword
// against the shield): what the title knew of them in a game frame, kept with that frame's hands and handed back to
// its late-hands filter with every picture's hand motions (SetLateHandsFilter). The contents are the title's own.
struct LateHandPair {
    bool Valid = false;
    float Data[64] = {};
};

// A game frame's hands for its draws (the title adapter -> the renderer's capture of the frame): each
// DrawnHand (its Pivot not yet known), its bone's origin in the world, and the game's camera then (eye, at
// and up in the world), to tell the hands' draws apart.
struct DrawnHands {
    DrawnHand Hands[2];
    // Each hand bone placed in first person's body frame this frame (at its controller, or held at a point or in a
    // pose from it: the bow, the sword stopped at a wall, the second hand on a handle), whether or not its DrawnHand
    // is valid for the late re-pose: its draws' matrices are found the same way (World) and the samples between game
    // frames blend them on their own, not with the rest of Link's model
    bool Placed[2] = {false, false};
    float World[2][3] = {};
    float Eye[3] = {}, At[3] = {}, Up[3] = {};
    bool CameraValid = false;
    LateHandPair Pair;
    // What goes with a hand without being on its bone. The bone a bow's string is drawn on goes with hand 1.
    bool StringValid = false;
    float String[3] = {};
    // The bone a Deku Stick is drawn on goes with hand 0
    bool StickValid = false;
    float Stick[3] = {};
    // Hand 0 is on what hand 1 holds (the string hand on the arrow): it goes with hand 1
    bool Together = false;
    // Actors drawn apart from his model, and the motion each goes with (RenderHandMotion's: a hand, or the chain)
    struct Thing {
        uint32_t Actor = 0U;
        int Motion = 0;
    };
    Thing Things[3];
    // A thing held in hand 0 that is a model of its own (its renderers, 0: none): it goes with that hand
    uint64_t HandItem[2] = {0U, 0U};
    // A fired hook's chain, from the hook to the hand (the world): its end at the hand alone goes with hand 1
    bool ChainValid = false;
    float ChainHook[3] = {}, ChainHand[3] = {};
};

// The title's last few game frames' hands, the newest first (CameraValid false: none that frame). The game's
// draws reach the capture while it is already on its next frame, so the newest is not always the one they were
// made with: the frame's close picks the one whose hands are where the draws have them.
struct DrawnHandFrames {
    static constexpr int kCount = 3;
    DrawnHands Frames[kCount];
};

// What a frame was drawn with: the pose the game's camera followed and the frustum's half-angles.
struct AppliedView {
    // First person's hands as this frame drew them: 0 the bone Link's left hand, 1 his right
    DrawnHand Hands[2];
    LateHandPair Pair;   // the frame's pair of held things (DrawnHands::Pair)
    bool HandsTogether = false;   // DrawnHands::Together
    bool ChainValid = false;      // DrawnHands' chain, in the game camera's view
    float ChainHook[3] = {}, ChainHand[3] = {};
    // Each controller's grip as this picture's hands were moved on to it (BeginPresentedView), by controller
    struct DrawnGrip {
        bool Valid = false;
        Pose Grip;
    };
    DrawnGrip Grips[2];
    Pose Head;
    Fov Frustum;
    bool HasFrustum = false;
    float EyeX[2] = {-0.032F, 0.032F};  // each eye's offset from the head along its x axis, metres
    int64_t AppliedXrTime = 0; // the headset frame's display time when the pose was taken
    int64_t GameXrTime = 0;    // ... when the game's camera took its pose (the late look keeps it)
    uint64_t Serial = 0;       // increases with every application
    // Room-scale's origin (SetRoomOrigin, local space) as the game's camera took this pose: the
    // eyes add the head's lean from it to that camera (it stands at Link's eyes)
    float RoomOrigin[3] = {0.0F, 0.0F, 0.0F};
    bool HasRoomOrigin = false;
    // How dark the picture is shown (SetViewDarkness as the game's camera took this pose): 0 as drawn, 1 black
    float Darkness = 0.0F;
    // Where between its two game frames a picture was sampled (InterpolateView's alpha; 1: a frame's own)
    float SampleAlpha = 1.0F;
};

// The view. VR is first person: vr.cfg's view key and the menus do not choose the third-person ones,
// which only the developer test switch TRIAEVUM_VR_VIEW reaches.
enum class ViewMode : uint8_t {
    Yaw,          // (tests) the game camera's heading only: the head alone decides pitch and roll
    Camera,       // (tests) the game camera's full orientation, the head's rotation on top
    FirstPerson,  // the camera at Link's eyes, as Majora's Mask VR's first person: the right stick
                  // turns, the left stick walks where the head looks, Link's own model is hidden
};

// Where the 3DS lower screen (the touch screen) is shown in the headset.
enum class LowerScreenAnchor : uint8_t {
    Wrist,    // over the left controller's wrist, turned to face the eyes (hidden while untracked)
    Head,     // below the view, following the head's heading
    Off,
};

// VR only: the headset's controllers are the game's controls. Set at start on the PC when VR is asked for: the
// game then takes no key, mouse button, wheel or mouse movement and no gamepad, for the game or for any window of
// its own. The window's own close button still closes it.
inline std::atomic<bool> DesktopInputIgnored{false};
// The Developer page is in the settings menu (it is hidden until asked for). Its test switches that could leave a
// player stuck, such as hiding dialogue, are only taken while it is.
inline std::atomic<bool> DeveloperSettingsShown{false};

struct Settings {
    ViewMode View = ViewMode::FirstPerson;
    float UnitsPerMetre = 40.0F;  // game units per metre (Majora's Mask VR's measure, the same engine scale)
    bool Stereo = true;           // a picture per eye (both drawn side by side on the eye canvas)
    float ResolutionScale = 1.0F; // the eye canvas relative to the headset's recommended size (0.5 .. 1.5)
    bool Canvas = true;           // draw off-screen at eye size, the window shows a copy (else: the window)
    float FovScale = 1.0F;        // the drawn field of view relative to the headset's (0.5 .. 1.0)
    bool Positional = true;       // head translation moves the eye
    bool LateHead = true;         // the eyes take where the head is just before they are drawn
    // The game's own camera follows the head (the frame is drawn with a predicted
    // head pose and the renderer corrects by the difference). Off (the default, as Majora's Mask
    // VR and Twilight Princess VR do it): the game's camera has no head in it at all, and the head
    // is applied to every draw just before the eyes are drawn, exact for every picture whatever
    // the interpolation did; the game's culling frustum is widened by CullWidening (tangents) so
    // turning the head does not show what it culled.
    bool GameCameraHead = false;
    float CullWidening = 3.0F;
    bool HeadsetRate = true;      // the game is interpolated to the headset's refresh rate
    float SnapTurnDegrees = 0.0F;    // first person: the right stick's snap turn (0: smooth turning,
    float TurnDeadZonePercent = 20.0F;
    float SmoothTurnDegreesPerSecond = 200.0F;   // Majora's Mask VR's default, at this speed)
    uint32_t FrameRateCap = 90;   // the most pictures a second (0: the headset's rate); the headset
                                  // is asked to run at it where the runtime lets it
    // Graphics in VR (render-time only; the flat game's saved settings are untouched): each eye
    // is a whole picture, so the costliest screen effects are off unless asked for
    bool AmbientOcclusion = false;
    bool Reflections = false;     // screen-space and water reflections
    // Single-pass stereo: both eyes' scene drawn in one pass, side by side on one target twice
    // the width, each draw prepared once and recorded for each eye (vr.cfg single_pass; the two
    // passes where an effect or a copy of the picture needs them). Read at start.
    bool SinglePass = true;
    // The eyes' anti-aliasing (vr.cfg vr_msaa): multisampling with 2 or 4 samples a pixel on the
    // game's own drawing, whatever the graphics settings' mode; 0 leaves the graphics settings'
    int Msaa = 0;
    // FXAA on the eyes' picture instead (vr.cfg vr_aa = fxaa): in the scan-out that draws each eye, no pass of its
    // own - a cheap smoothing of jagged edges
    bool Fxaa = false;
    bool MarketCulling = false;     // Static daytime Market geometry, fixed at startup
    bool MotionReuse = false;       // SpaceWarp dynamic uniform layout, fixed at startup
    bool VertexLighting = false;   // VR balance of existing native vertex lights
    // The player's own texture pack (an Azahar or Citra pack in a folder named Textures beside the game's
    // program, on a standalone headset in the app's own files folder, found at start): the game drawn with
    // the pack's textures, or with its own (vr.cfg hd_textures). Without a pack there it changes nothing.
    bool HdTextures = true;
    // The player's own music files (from the 2026 Ocarina of Time, in a folder named Music beside the Textures one):
    // played in place of the game's music, or not (vr.cfg music_2026). A track without a file keeps the game's.
    bool Music2026 = true;
    // Fences, ladders, railings, bars, wire and vines modelled in 3D from the game's own flat ones
    // (vr.cfg models_3d); off: the flat ones
    bool Models3d = true;
#if defined(__ANDROID__)
    // A standalone headset (Quest): the graphics settings' per-pixel lighting and shadow maps
    // cost several times the game's own lighting for each eye, so they are off unless asked for
    bool Grass = false;
    bool EnhancedLighting = false; // per-pixel lighting (off: the game's own, the 3DS's)
    bool Shadows = false;          // directional and point-light shadow maps (need the lighting)
    // Even pacing: while the eyes cannot keep the headset's rate (under 85% of its frames get a
    // new picture), the game is paced to half of it, each picture shown for two frames (the
    // headset turns it with your head in between): an uneven mix of one and two judders
    bool AdaptiveRate = true;
#else
    bool AdaptiveRate = false;
    bool Grass = true;
    bool EnhancedLighting = false;
    bool Shadows = false;
#endif
    // Fixed foveation: each eye's centre at full rate, its edges (blurred by the lenses anyway)
    // shaded in 2x2 or 4x4 blocks. 0 off, 1 low, 2 medium, 3 high. Read at start (the renderer's
    // pipelines are made for it: a change compiles every eye pipeline again at the next start). Off by default.
    int Foveation = 0;
    // Dynamic resolution: when the GPU's time on a picture nears what the paced rate allows, the eyes are
    // drawn into a smaller part of their images (down to DynamicResolutionMin of each side) and the
    // headset is shown that part over the same view; whole again when there is room. Applies while playing.
    bool DynamicResolution = false;
    float DynamicResolutionMin = 0.85F;
    // Application SpaceWarp (XR_FB_space_warp; vr.cfg spacewarp = 72, 90 or 120 - 1 is 90 - the VR menu's
    // Performance page, or TRIAEVUM_VR_SPACEWARP; read at start): the headset at that refresh rate whatever
    // frame_rate_cap says, the game drawn at exactly half of it (36, 45 or 60 a second), the headset making the
    // frame between. While half is not kept, the headset's next lower rate in turn (to 72 Hz), back up when the
    // GPU has room; dynamic resolution aims at half the rate in use. 0: off.
    // With spacewarp_motion 0, zero motion and far depth are handed over (TimeSplitters 2 VR's recipe). While it is paused (too few pictures)
    // or the runtime turns it down, frame_rate_cap and even pacing pace the pictures at that refresh rate.
    uint32_t SpaceWarpHz = 0;
    // Its motion vectors (vr.cfg spacewarp_motion): 0 none (zero motion, far depth), 1 each
    // opaque thing's own motion and depth drawn for every picture (the renderer's motion pass), the vectors' y
    // pointing up (GL's, as TimeSplitters 2 VR uses on the Quest), 2 the same with y pointing down
    // (Vulkan's, the image's rows)
    int SpaceWarpMotion = 1;
    // A standalone headset's (Quest's) clocks (XR_EXT_performance_settings): 0 power savings,
    // 1 sustained low, 2 sustained high, 3 boost (the most, while the headset stays cool enough: it
    // heats and drains the battery sooner; the CPU's only while the game is short of time)
    int CpuLevel = 2;
    int GpuLevel = 2;
    // The headset's compositor on the game's picture (XR_FB_composition_layer_settings, Quest):
    // 0 off, 1 normal, 2 quality
    int Sharpening = 0;
    int Supersampling = 0;
    // A small readout on the HUD panel: pictures a second, the pacing, the eyes' and the game's time
    bool ShowPerformance = false;
    LowerScreenAnchor LowerScreen = LowerScreenAnchor::Wrist;
    float LowerScreenWidth = 0.08F;                       // metres, the panel's visible width
    float WristOpacity = 0.65F;                           // the wrist panel's opacity, 0.2 .. 1
    bool RidingStaminaWrist = false;                      // Forward by default, or on the right wrist
    // The minimap on the wrist (the game's own, cut from the HUD): where it sits by the left wrist's panel (as you
    // see it) or under the right wrist's A button, its size (times its usual) and its opacity (0: not shown)
    enum class WristMapPlace { Below, Above, Left, Right, RightWrist };
    WristMapPlace WristMap = WristMapPlace::Below;
    float WristMapSize = 1.0F;                            // 0.5 .. 2
    float WristMapOpacity = 1.0F;                         // 0 .. 1
    // The right wrist's A button prompt (its ring and word), fixed (no vr.cfg keys): moved from the right display's
    // place by metres in the right controller's aim space with its roll about the forearm taken out (x right, y up,
    // z back towards the elbow), and sized (times its usual). The carrots and the minimap under it keep their places.
    float WristAOffset[3] = {-0.02F, -0.04F, -0.06F};
    float WristASize = 2.0F;
    // Each wrist display lifted off its wrist (+) or brought closer to it (-), metres along the controller's aim
    // space up: [0] the left wrist screen (and its minimap), [1] the right wrist's display (A button, carrots, minimap)
    float WristLift[2] = {0.0F, -0.06F};                  // -0.10 .. 0.15 each
    float WheelOpacity = 0.25F;                           // the item wheel's background, 0.1 .. 1 (its icons stay solid)
    float WheelHold = 0.5F;                               // seconds the grip or Y is held to open a wheel, 0 (at once) .. 0.5
    float LowerScreenOffset[3] = {0.0F, 0.07F, 0.17F};    // wrist: metres in the controller's aim space
    int LowerScreenRotation = 0;                          // extra quarter turns of the picture (0..3)
    bool HudPanel = true;         // the HUD on a panel of its own in front of the eyes (else: in the picture)
    float HudDistance = 2.0F;     // metres ahead of the eyes (Majora's Mask VR's default)
    float HudWidth = 3.0F;        // metres, the panel's width (its height follows the 3DS screen, 5:3)
    // While a menu (the settings window) is open the panel is the menu's, as in Majora's Mask VR:
    // fixed in the room, level, ahead of where the head looked when it opened
    float MenuDistance = 1.8F;    // metres
    float MenuWidth = 1.6F;       // metres
    // The cinema (Majora's Mask VR's theatre): the title, the file select and cutscenes are a flat
    // 16:9 picture with the game's own camera and HUD, on a screen fixed in the room, level, ahead
    // of where the head looked when it began, black around it
    bool Cinema = true;
    float CinemaDistance = 3.0F;  // metres
    float CinemaWidth = 3.6F;     // metres
    // The cinema's 3D, as the 3DS's own: each eye from a camera beside the other, the game
    // camera's look-at point (Link, mostly) on the screen, the rest behind it or in front. 1: the
    // most that is comfortable on the screen (the far distance 1.5 % of its width apart for the
    // two eyes, 5.4 cm on the 3.6 m screen); 0: flat. 0 .. 1.15 (more would make the eyes
    // diverge). Off: 0 whatever vr.cfg says.
    float CinemaDepth = 0.0F;
    // The title, its intro and the file select in that 3D too (false, the default: flat on the
    // screen, one picture with its menus in it; cutscenes keep CinemaDepth)
    bool TitleStereo = false;
    // Cutscenes in the world, not on the cinema screen: during a cutscene in play the view stands at the
    // game's cutscene camera and faces its heading (the head's turn and lean on top, rebased at each
    // cut; pitch and roll the head's own), Link drawn; the title and file select keep the cinema.
    // Only the cutscenes of the game's camera list (oot3d_vr_camera.cpp kCutsceneViews) stand there: the
    // others are seen from Link's eyes, his model hidden
    bool FirstPersonCutscenes = false;
    // The Megaton Hammer's blow on the trigger (hammer_trigger): for seated play; off, only the swing strikes
    bool HammerTrigger = false;
    // What a bottle holds drunk or let out with the trigger instead of a shake (bottle_trigger), for anyone a shake is
    // hard for; an empty one always catches by its swing
    bool BottleTrigger = false;
    // Looking down shows Link's whole body, posed under the player's head, in place of his boots alone (show_body)
    bool ShowBody = false;
    // Link's arms from his shoulders to the hands, with his body or without it (show_arms)
    bool ShowArms = false;
    // The first-person town (the Market, its Entrance, the back alley, the Temple of Time's front built up
    // for first person: walls, houses, backdrops, joined areas). On by default (vr.cfg first_person_town; the
    // older town_rebuild line is ignored). Off: the game's own town models, made for its fixed cameras, gaps and
    // all. Every town area is first person either way (vr.cfg fixed_camera_view is retired).
    bool TownRebuild = true;
    // First person's hands (Majora's Mask VR): the dominant hand holds the sword and the items and
    // draws the bow's string, the other the shield and the bow
    bool LeftHanded = false;
    // The pause panel's button: both stick clicks together, or the left controller's Menu button. The PC's default is
    // the sticks (a streaming app such as Virtual Desktop takes the Menu button for its own menu); a Quest on its own
    // has the Menu button only (no vr.cfg key there).
#if defined(_WIN32)
    bool PauseWithSticks = true;
#else
    bool PauseWithSticks = false;
#endif
    float Haptics = 0.7F;         // the controllers' vibration strength (0: none)
    // The aim reticle (Majora's Mask VR's): the game's hookshot reticle where the hookshot and the
    // bow would hit
    bool AimReticle = true;
    // Aiming the bow, the slingshot and the Hookshot: how far small hand movements are steadied, 0 (the hand as it
    // is) .. 75 per cent (vr.cfg aim_smoothing).
    float AimSmoothing = 60.0F;
    // The hookshot's aim: a red dot where it would hit, and a thin red beam from the hand to it
    bool HookDot = true;
    // The sword drawn and put away by a button too (Y). Off, the default: only from over the shoulder
    bool SwordButton = false;
    bool HookBeam = false;   // Off: only the dot is drawn
    // The size of Link's hands and of what they hold (sword, shield, bow, items) against the game's
    // own: 0.5 .. 1.5
    float HandScale = 0.75F;
    // HandScale is adult Link's; child Link has his own (vr.cfg hand_scale_child). A file without it gives
    // him hand_scale's.
    float HandScaleChild = 0.75F;
    bool HandScaleChildGiven = false;
    bool StalfosPoise = false;
    bool ContactHaptics = false;
    bool TrialShieldRecoil = false;
    // Bombs, Deku Nuts and Bombchus thrown by hand (the trigger let go as you throw)
    bool HandThrow = true;
    bool GrabCue = true;
    bool FishingReverseReel = false;
    bool RedGanondorfBlood = false;
    // What VR adds to adult Link's Hyrule Field: the enemies by day and night (vr.cfg field_enemies), and the Cave of
    // Trials under its stone column (vr.cfg cave_of_trials)
    bool FieldEnemies = true;
    bool CaveOfTrials = true;
    // What is thrown by hand (a bomb, a pot, a rock): its speed against the hand's own (1: as thrown);
    // and a bomb's fall while it flies against a real thing's at your own scale (1: as a real thing
    // thrown; 0: the game's own fall, two or three times as hard - a throw then drops short)
    float ThrowGain = 1.0F;
    float ThrowGravity = 1.0F;
    // The drawn hands' steadiness (vr.cfg hand_smoothing, milliseconds 0 .. 40): Majora's Mask VR's held
    // item smoothing on the hands' late look (lighter the faster they move), and that much less of its
    // look ahead (none from 24 ms) - the further ahead a hand is predicted, the more it shakes. 0: as
    // the headset predicts it, no smoothing
    float HandSmoothing = 12.0F;
    // The Sound page (vr.cfg sound_music, sound_effects, sound_voices, sound_ambience, sound_interface:
    // percent 0 .. 100): the game's own sound players' volumes, on top of the master volume (the runtime's
    // Audio settings); low_health_alarm 0 leaves out the beeping at low health
    int SoundMusic = 100;
    int SoundEffects = 100;
    int SoundVoices = 100;
    int SoundAmbience = 100;
    int SoundInterface = 100;
    bool LowHealthAlarm = true;
    // Directional sound (vr.cfg sound_3d, the Sound page's "3D sound"; TRIAEVUM_VR_SOUND_3D overrides it for a
    // run): the game's positioned sounds heard from where they are around the head, through measured ears
    // (oot3d_vr_audio3d). 0: the game's own stereo mix, unchanged
    bool Sound3d = true;
    // An area's name as you enter it (the game's own picture of it) is on a panel of its own where the HUD
    // panel is, enlarged and sharpened. AreaNameSize: against the game's own size on
    // the HUD panel (0.5 .. 2); AreaNameScale: its picture enlarged 1, 2 or 4 times, its edges kept sharp
    float AreaNameSize = 1.0F;
    int AreaNameScale = 4;
    // Ladders, vines and ledges climbed by hand: a trigger held, pulls drive the game's climb
    bool HandClimb = true;
    // Majora's Mask VR's world-scale calibration: at each recentre your eye's height above the
    // headset's floor (its STAGE space; StandingEyeHeight without one, e.g. the boundary off) is made
    // Link's standing eye height - the game units a metre become his eye height over yours, so your
    // real floor is his, for the child and the adult alike; the head, the hands, their reach and
    // room-scale's steps all take that scale (first person only; off: UnitsPerMetre as set)
    bool WorldScale = true;
    float StandingEyeHeight = 1.70F;   // metres, floor to eyes, without the headset's floor
    // Your own height instead of the headset's floor (which can be wrong by tens of centimetres, so that
    // bending down to the boots takes the view through the ground): your
    // eyes taken as 0.936 of it at each recentre - recentre standing up straight
    bool FitHeight = false;
    float PlayerHeight = 1.75F;        // metres
    // Climbing a ladder, a vine or a climbable wall: the view at Link's body (not his head, which leans
    // into it), as Majora's Mask VR's, and this much further back (metres), the hands at the ladder
    float ClimbBack = 0.1F;
    // How fast the game's day and night pass against the game's own pace: 0.25 (days and nights
    // four times as long) .. 2 (twice as fast); 1 as the game (the clock's own steps scaled, its
    // jumps - the Sun's Song, sleeping, a scene's arrival - left alone)
    float DaySpeed = 1.0F;
    // Where the bubble with what someone says stands: above their head, or in front of them at a comfortable height.
    // DialogueOnPanel: no bubble, but the game's own box on the panel ahead, which goes with the head
    bool DialogueInFront = false, DialogueOnPanel = false;
    // The dark background behind those words, 0 (none) .. 1 (solid), and the size of bubble and words together
    float DialogueOpacity = 0.8F, DialogueSize = 1.0F;
    // How fast King Zora shuffles aside for Ruto's letter against the game's own pace, 1 .. 5
    float KingZoraSpeed = 1.0F;
    // Follow a Z-targeted enemy. 0 = Off, 1 = Gentle (what an older file's on means), 2 = Tight.
    int LockOnOrbit = 0;
    // Room-scale (first person): walking in the room walks Link, through the game's collision
    // (walls and drops stop him; what he cannot take stays a lean, at most 35 cm)
    bool RoomScale = true;
    // Where the left stick walks (vr.cfg walk_direction = head or hand): the way the head looks (the default, as
    // Majora's Mask VR), or the way the left hand - the stick's own - points, so the head can look round while
    // walking on. Turning and where Link faces standing still stay the head's.
    bool WalkByHand = false;
    // Z-targeting (lock-on) at all in first person (off: nothing presses the game's Z)
    bool LockOn = false;
    // The HUD panel ahead of you (the game's UI: the file select, menus, the pause screens, text
    // boxes; on by default; off hides all of that, the wrist and the item wheel stay)
    bool HudLayer = true;
};

// The wrist screen (the 3DS lower screen on the left wrist): collapsed to its VIEW button (the
// default) or expanded; where the headset last showed it (LOCAL space), for the fingertip's touches
struct WristScreen {
    bool Valid = false, Expanded = false;
    bool Grid = false;               // the item grid shown (Rect: its 320 x 240 canvas)
    float Position[3] = {}, Orientation[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    float Size[2] = {};              // metres along the shown image's x and y
    float Rect[4] = {};              // the shown part of the image: x, y, width, height (pixels)
    uint32_t ImageWidth = 0, ImageHeight = 0;
    bool Screen = false;             // (the HUD panel) the cinema's flat screen, the picture on it (SetMenuOnScreen)
};
[[nodiscard]] bool LatestWristScreen(WristScreen* out);
// The START menu's item grid panel as last shown (its Rect the grid canvas, 320 x 240)
[[nodiscard]] bool LatestPauseGrid(WristScreen* out);
void SetWristExpanded(bool expanded);
[[nodiscard]] bool WristExpanded();
// The game's lower screen in its normal layout (play, no page, no Ocarina): the collapsed button
// shows it live, else a snapshot of its VIEW button (taken while `plain`: no Navi glow)
void SetWristScreenNormal(bool normal, bool plain);
// The HUD panel ahead split round the parts on the wrists (the minimap, the A ring, the carrots): play in
// first person with no pause page and no text box - the game's cutscene mode too (an area's walk-in, a
// door), which `normal` above leaves out, so that the map and the action icon do not show ahead for a
// moment during an area's transition
void SetHudOnWrists(bool split);
[[nodiscard]] bool HudOnWrists();
// The fingertip's dot on the wrist screen (LOCAL), shown while it is set (this frame); with
// `orientation`, turned as that (the HUD panel's), else as the screen it is on
void SetWristDot(bool shown, const float position[3], const float orientation[4] = nullptr);
// The aim marker (LOCAL): where the bow, the slingshot or the hookshot in hand would hit - the
// reticle's three marks and its ammo count (Kind 0), or the hookshot's red dot and its beam from
// the hand (Kind 1); Hit false: nothing in reach (drawn fainter at the reach's end). Set each game
// frame by the game side (oot3d_vr_combat.cpp), shown while fresh.
struct AimMarker {
    static constexpr int Push = 3, Lift = 4;
    bool IsGrab() const { return Kind == Push || Kind == Lift; }
    float Normal[3] = {};        // Reachable face, outward in tracking space
    bool Shown = false, Hit = false, Beam = false;
    bool Target = false;         // The hookshot's dot yellow: on what it grabs, or an actor - an enemy, a target
    int Kind = 0;
    int Ammo = -1;               // None: no number
    float Position[3] = {};
    float Hand[3] = {};          // The beam's start
    // The grips Position was found from: the marker moves on with the weapon as each picture draws it
    // (AimMarkerInPicture). OneHand: rigidly with Grips[0]. TwoHands: on the line from Ends[1] (with Grips[1])
    // through Ends[0] (with Grips[0]), as far along it as it was.
    enum class Aim { Still, OneHand, TwoHands };
    Aim Follows = Aim::Still;
    int Controllers[2] = {0, 0};
    Pose Grips[2];
    float Ends[2][3] = {};
    // The renderer's fade in and out of the bow's reticle: its opacity and its size against its own
    float Opacity = 1.0F, Scale = 1.0F;
};
// A name card as the game draws it on the top screen - an area's as you enter it (256 x 32), a boss's as it
// is introduced: the title
// card's IA8 picture (pc 0x004228E4), its tiled texels and their hash, the draw's colour (brightness x 3,
// alpha - the game's fade in and out), and where it is on the top screen (400 x 240, y down) and how big,
// in its pixels (it grows a little as it fades). Set by the HUD replay, which leaves it off the HUD panel
// then; shown on its own panel while fresh
struct AreaNameCard {
    uint64_t Hash = 0;
    uint32_t Width = 0, Height = 0, Format = 0;
    std::vector<uint8_t> Texels;
    float Colour[4] = {1.0F, 1.0F, 1.0F, 1.0F};
    float Centre[2] = {200.0F, 120.0F};
    float Size[2] = {256.0F, 32.0F};
    bool Cinema = false;   // Drawn in the cinema's picture - a cutscene's: over the cinema screen
};
void SetAreaNameCard(const AreaNameCard& card);
// The title's two version cards on panels of their own over the cinema screen, in front of its picture (game thread,
// each frame while shown): their picture side by side (left card then right card, each Width x Height RGBA, rows
// from the top), its hash (painted again only when it changes), and their places in the cinema picture's units (its
// height 240): each card's size, each card's centre (x from the picture's middle, y down from its top) and opacity.
// The part of a card beyond the picture's edges is not shown (cards that slide in or out). Fresh for a quarter of a
// second.
struct SideCards {
    uint64_t Hash = 0;
    uint32_t Width = 0, Height = 0;   // One card's picture
    std::vector<uint8_t> Pixels;      // 2 * Width x Height RGBA
    float Size[2] = {103.5F, 138.0F};
    float Centre[2][2] = {{-147.0F, 113.0F}, {157.0F, 113.0F}};
    float Alpha[2] = {1.0F, 1.0F};
};
void SetSideCards(const SideCards& cards);
[[nodiscard]] bool LatestSideCards(SideCards* out);
[[nodiscard]] bool LatestAreaNameCard(AreaNameCard* out);
void SetAimMarker(const AimMarker& marker);
[[nodiscard]] bool LatestAimMarker(AimMarker* out);
// The bow's (or slingshot's) shots left as the reticle shows them, kept while it fades after a shot (-1: none)
void SetAimAmmo(int ammo);
[[nodiscard]] int LatestAimAmmo();
// The HUD panel as last shown (LOCAL; Rect: the top screen's 400 x 240 canvas): the pause screens
// (the 3DS touch screen, on the top screen in this port) are pointed at and touched on it
[[nodiscard]] bool LatestHudPanel(WristScreen* out);
// Where the top screen's canvas (400 x 240) is drawn on the HUD panel, as fractions of the panel
// (x, y, width, height): noted by the HUD's scanout, read by the pause screens' pointer
void NoteHudCanvas(float x, float y, float width, float height);
[[nodiscard]] bool HudCanvas(float out[4]);
// The wrist item grid (the game's, oot3d_vr_wrist_grid.h) shown on the expanded wrist instead of
// the lower screen: the HUD image's grid region (4:3, beside the wheel's square), upright
void SetWristGrid(bool shown);
[[nodiscard]] bool WristGridShown();
bool HudGridRegion(uint32_t* x, uint32_t* y, uint32_t* width, uint32_t* height);
// The wrist panel (the HUD's hearts, magic, keys, A and the Ocarina button, drawn by the game side):
// the HUD image's square beside the grid region; its canvas 240 x 240 units
bool HudWristRegion(uint32_t* x, uint32_t* y, uint32_t* side);
// The START menu's item grid in front (the grid region, pointer driven): shown, and where (the
// headset thread sets it each frame it shows it, for the pointer)
void SetPauseGrid(bool shown);
[[nodiscard]] bool PauseGridShown();
// The VIEW button on the lower screen image (pixels of a 240 x 320 image, scaled to others)
inline constexpr float kWristViewRect[4] = {183.0F, 0.0F, 57.0F, 57.0F};

void SetRequested(bool requested);
// --vr or TRIAEVUM_VR=1 (TRIAEVUM_VR_FAKE=1 implies it).
[[nodiscard]] bool Requested();
[[nodiscard]] bool Fake();
[[nodiscard]] const Settings& CurrentSettings();

// Loads the OpenXR runtime and finds the headset (idempotent). False: no VR this run.
bool Start();
// A headset (or the fake one) is available.
[[nodiscard]] bool Available();
// Why Start found no headset: the runtime's last message, for the player. Empty when a headset was found.
[[nodiscard]] std::string StartFailure();
// A PC start with VR asked for and no headset to use. The PC game is VR only (it takes no keyboard, mouse or
// gamepad input), so the start ends with a message to the player instead of going on in a window.
struct NoHeadset : std::runtime_error {
    // graphicsFailed: a headset was found and its graphics could not be set up (the message then says that,
    // not that no headset was found).
    explicit NoHeadset(const std::string& reason, bool graphicsFailed = false)
        : std::runtime_error(reason), GraphicsFailed(graphicsFailed) {}
    bool GraphicsFailed;
};
// VR was asked for and a headset (or the fake one) is there: the window and picture take the
// eye's shape. Without a headset a --vr run ends with a message on the PC and plays in the window elsewhere.
[[nodiscard]] inline bool Active() { return Requested() && Available(); }
// The headset's session is running (fake: always, once started).
[[nodiscard]] bool Running();
// The runtime's recommended per-eye image size (fake: 1440 x 1584).
bool RecommendedEyeSize(uint32_t* width, uint32_t* height);
// A window size with the eye's shape that fits the desktop: the game's picture (and so the image
// the headset gets) is the window's. False when VR is not available or the eye canvas is used.
bool SuggestedWindowSize(uint32_t* width, uint32_t* height);

// The eye canvas: the game is drawn off-screen at one eye's size (the recommended size times
// Settings::ResolutionScale); with stereo the canvas holds both eyes side by side (twice as
// wide). The window shows a copy of the left eye. False: no canvas (the window is the picture).
// The game's picture is one eye: Fast3dWindow reports this size as the window's.
bool CanvasEyeExtent(uint32_t* width, uint32_t* height);
// Both eyes are drawn (the canvas is active and Settings::Stereo).
[[nodiscard]] bool StereoActive();
// The HUD panel (canvas mode and Settings::HudPanel): the HUD and menus the host draws go to an
// image of this size of their own, transparent around them, which the headset shows as a quad
// fixed in front of the eyes. 5:3 like the 3DS top screen. False: the HUD stays in the picture,
// as it does in the flat cinema (the render thread's frame's, RenderCinema; the game thread asks
// with its own frame's). The cinema in 3D keeps the panel: the headset lays it on the screen, so
// the HUD is at the screen's depth in both eyes, as on the 3DS.
bool HudExtent(uint32_t* width, uint32_t* height);
bool HudExtent(bool cinema, uint32_t* width, uint32_t* height);
// The HUD image holds a square below the HUD panel's part for first person's item wheel, which
// the headset shows at the hand while it is open: its place in the image (pixels).
bool HudWheelRegion(uint32_t* x, uint32_t* y, uint32_t* side);
// The item wheel's width in the headset (Majora's Mask VR's slots 0.14 m out, 0.1 m wide).
inline constexpr float kWheelQuadMetres = 0.46F;
// The item wheel is open at `anchor` (LOCAL space; its plane faces the anchor's heading), or not
// (game thread); the headset thread shows it there.
void SetWheel(bool open, const Pose& anchor);
bool WheelOpen(Pose* anchor);
// The bow's arrows beside the hand that holds it, in the wheel's square of the HUD image (never with a wheel): shown or
// not (game thread); its place now, on the string hand's side of the bow and facing the eyes, as the hand is drawn
// (false: not shown, or the hand is not tracked).
inline constexpr float kArrowPickerMetres = 0.21F;
void SetArrowPicker(bool shown, int hand);
bool ArrowPickerPose(Pose* pose);

// The cinema (Settings::Cinema): the game thread found the title, the file select or a cutscene
// (each frame, before the frame's presentation is laid out). Its frame keeps the game's own camera
// and field of view, a 16:9 picture with the HUD in it, drawn once (no eyes), which the headset
// shows on the cinema screen. Leaving the cinema recentres, as Majora's Mask VR does.
void SetCinema(bool cinema);
// ... and that it is the title, its intro or the file select (not a cutscene): flat on the screen
// unless Settings::TitleStereo (game thread; the render thread's frame takes it with its cinema state)
void SetCinemaTitle(bool title);
[[nodiscard]] bool CinemaTitle();
void SetRenderCinemaTitle(bool title);
// First person's view kept out of walls and water (game thread, once a game frame): the head's
// offset from the recentre drawn at most `maxOffsetMetres` long, then raised by `liftMetres`
// (infinity and 0: as tracked). The renderer applies it to every picture's head.
void SetHeadBounds(float maxOffsetMetres, float liftMetres);
// Room-scale: the head offset (LOCAL space, metres, from the recentre) that Link's body has taken
// up; the head bounds above hold what is left of the head's offset (its lean)
void SetRoomOrigin(const float local[3]);
// First person under the ground (game thread, with each camera update): the eyes have gone below the surface
// Link fell from on his way out of the area (a grotto's hole) - the headset shows the pictures that far darkened
// (0 as drawn .. 1 black), where the flat game's camera stayed above and faded out
void SetViewDarkness(float darkness);
// The first-start shader screen (game thread, each frame): while set the headset shows nothing of the game - no
// eyes' picture, no cinema screen - only the panel ahead with the notice and its bar; the game runs unseen beneath
void SetPreparationCover(bool cover);
[[nodiscard]] bool PreparationCover();
// The end credits (game thread, each frame): the HUD panel - where the game's credits text is drawn - is shown as a
// theatre screen fixed in the room, placed as the shader screen is (level, cinema_distance ahead of the head; a
// recentre places it again)
void SetCreditsPanel(bool credits);
[[nodiscard]] bool CreditsPanel();
// The curtain (game thread, at a hard switch: play ending to the title, a load the player should not see): the whole
// headset view - the eyes' picture, the cinema screen, the HUD and every panel - goes to black over `seconds` (closed)
// or comes back over `seconds` (open). The compositor darkens every layer by it each headset frame, evenly in
// brightness; a change halfway runs from where it is. CurtainLevel: how dark now (0 open .. 1 black, any thread).
void SetCurtain(bool closed, float seconds);
[[nodiscard]] float CurtainLevel();
[[nodiscard]] bool CurtainClosed();   // Closed, or closing
// The menu state of the HUD picture being drawn (render thread, before the frame's HUD is copied: the window host
// puts it in its render stream as the frame's UI is laid out): the compositor places the HUD panel by the state its
// picture was drawn with, never by the live one - no HUD shown magnified on the menu's place, no menu head-locked
inline constexpr uint8_t kRenderMenuOpen = 1U;    // SetMenuOpen's
inline constexpr uint8_t kRenderPanelFixed = 2U;  // SetPanelFixed's
// The wrist cut-outs travel with the same image, including on repeated frames.
inline constexpr uint8_t kRenderHudOnWrists = 4U;
inline constexpr uint8_t kRenderHudMirrored = 8U;
inline constexpr uint8_t kRenderHorseStamina = 16U;   // Native carrots on this HUD image
void SetRenderMenu(uint8_t bits);
// The dialogue page of the HUD picture being drawn, tagged and used as its menu state is: that part of the picture is
// shown over a bubble in the room (vr_dialogue.h), not on the panel ahead
void SetRenderDialogue(const DialoguePage& page);
[[nodiscard]] DialoguePage RenderDialogue();
// ... of a picture that shows an earlier frame's HUD again, over a page without its letters yet: the page those are of.
// It counts instead of the frame's own until the next HUD drawn (nullptr)
void HoldRenderDialogue(const DialoguePage* page);
// The HUD image's lower strip left of the wrist's square: the wheel's and the item grid's, free while someone talks
bool HudWordsRegion(uint32_t* x, uint32_t* y, uint32_t* width, uint32_t* height);
// Who speaks now (game thread, each frame of a conversation)
void SetDialogueSpeaker(const DialogueSpeaker& speaker);
[[nodiscard]] DialogueSpeaker LatestDialogueSpeaker();
// A place on the game's top screen (400 x 240, y down) on the HUD panel, both as parts of the panel (0 .. 1), and the
// panel's width one of the top screen's pixels takes
void TopScreenOnPanel(float x, float y, float panelAspect, float out[2], float* pixel);
// The smooth transitions (the curtain, the menu panel's fade and its place by its picture, play kept in first person
// to its end, the game over's panel): on unless TRIAEVUM_VR_TRANSITIONS=0: hard switches, for
// comparison
[[nodiscard]] bool SmoothTransitions();
// Tests (TRIAEVUM_VR_DUMP with TRIAEVUM_VR_DUMP_EVERY): the numbered picture dumps start again at this time of
// the fake headset's clock (seconds), instead of TRIAEVUM_VR_DUMP_SECONDS - from an event, such as a test warp
void DumpPicturesFrom(float seconds);
// Tests (TRIAEVUM_VR_FAKE_HAND_SEQ with TRIAEVUM_VR_FAKE_HAND_SEQ_FROM_EVENT=1): the fake hands' sequence of places
// timed from this time of the fake headset's clock (seconds) - from an event, such as a lift
void FakeHandSequenceFrom(float seconds);
// Z-targeting (lock-on) in first person (Settings::LockOn: off by default), changed while playing
// from the settings window and saved to vr.cfg
[[nodiscard]] bool LockOnEnabled();
void SetLockOnEnabled(bool enabled);
// The HUD panel ahead of you (Settings::HudLayer: hidden by default), changed while playing from
// the settings window and saved to vr.cfg; visible now: shown, or the settings window is open (it is
// drawn on the panel)
[[nodiscard]] bool HudLayerShown();
void SetHudLayerShown(bool shown);
[[nodiscard]] bool HudLayerVisible();
// The graphics settings' per-pixel lighting (and with it the shadow maps) in VR
// (Settings::EnhancedLighting: off by default on a standalone headset), changed while playing from
// the settings window and saved to vr.cfg. The renderer reads it each frame; a change bumps the
// graphics settings' revision as F2's native presentation does.
// A real headset's session exists but is not focused (asleep, taken off, its system menu up): the
// game holds meanwhile. After the runtime ended the session (EXITING, lost) it is false.
[[nodiscard]] bool HeadsetUnfocused();
// The runtime ended the session (the headset's own Quit, a lost session): a standalone headset's
// game quits then
[[nodiscard]] bool RuntimeEndedSession();
// The performance readout (vr.cfg show_performance): the last second's figures
struct PerformanceReadout {
  float PicturesPerSecond = 0.0F;      // new eye pictures drawn
  float EyeMilliseconds = 0.0F;        // both eyes on the render thread, a picture
  float NewFrameShare = 0.0F;          // the headset's frames with a new picture (0..1)
  float DrawToHeadsetMilliseconds = 0.0F;
  float GuestShare = 0.0F;             // the game logic's share of its thread's time (0..1)
  uint32_t HeadsetHz = 0U;
  uint32_t FramesPerPicture = 1U;      // even pacing's (and the cap's) frames a picture
};
[[nodiscard]] PerformanceReadout LatestPerformance();
// The VR menu's Log an issue: the data folder (data/ beside the executable; the app's own files on
// a standalone headset), vr.cfg's path, and the headset's latest pictures (both eyes, the HUD
// panel, the lower screen) written as PNGs into `folder` by the render thread
[[nodiscard]] std::string DataDirectory();
[[nodiscard]] std::string SettingsPath();
void RequestIssuePictures(const std::string& folder);
// The game logic's time running (the frame loop, each guest run): for the readout
void NoteGuestSeconds(double seconds);
// How busy the game's and the render thread are, a frame at a time: the seconds at work and since the frame before
// (its waits for the other thread, the GPU and the headset are not work). What a standalone headset's CPU boost is
// asked for by (vr_cpu_boost.h). `held`: the game does not run (a menu, the headset away).
void NoteGameThreadTime(double busy, double gap, bool held);
void NoteRenderThreadTime(double busy, double gap);
// True, a few seconds apart: a picture has just taken the GPU longer than pictures are apart (its milliseconds), and
// the next one's draws are worth a line in the log. A standalone headset's; TRIAEVUM_VR_HEAVY_PICTURES=1 a PC's too,
// =test every few seconds whatever the GPU took, =0 never.
bool TakeHeavyPicture(float* gpuMs);
// A scene change - an arrival after a load or warp, or a frame that is not gameplay (a transition,
// a fade, a cutscene): even pacing does not judge the next few seconds by the pictures' share
void NoteSceneChange();
// Scene tag for the headset cadence log only. Does not change any pacing timers.
void NotePacingScene(int scene);
[[nodiscard]] bool EnhancedLightingOn();
void SetEnhancedLightingOn(bool on);
// The player's own texture pack: whether the game found one in its Textures folder as it started. The eyes'
// pictures take the pack only then (vr.cfg hd_textures), and the menu's row is offered only then.
void SetTexturePackFound(bool found);
[[nodiscard]] bool TexturePackFound();
// The settings window's VR tab: one vr.cfg setting changed while playing, as its file line
// (key, value), clamped as the file's; the line is rewritten in vr.cfg. False: no such key. The
// settings read only at start (resolution_scale, foveation, view, headset_rate, stereo) apply at
// the next start.
bool SetSetting(const std::string& key, const std::string& value);
// vr.cfg's values as saved (CurrentSettings is this run's: the at-start ones differ until restart)
[[nodiscard]] const Settings& SavedSettings();
// A file in vr.cfg's form (key = value lines, # comments) read as vr.cfg is: this headset's defaults, then each
// key's first line, clamped as SetSetting clamps; without the environment's test overrides. The per-save-file sets
// (oot3d_vr_file_settings.h) are such files.
[[nodiscard]] Settings ReadSettingsFile(const std::string& path);
// A key SetSetting knows (vr.cfg's)
[[nodiscard]] bool IsSettingKey(const std::string& key);
// vr.cfg's mark that vr_lighting and vr_shadows hold this version's default or the player's own choice. Older PC
// versions wrote both as 1; a file, or a save file's set, without the mark has them turned off once.
inline constexpr const char* kLightingChosenKey = "vr_lighting_chosen";
// The headset the game runs on: on Android from ro.product.device (eureka Quest 3, panther Quest 3S, hollywood
// Quest 2, seacliff Quest Pro), else the PC. TRIAEVUM_VR_HEADSET=quest3|quest3s|quest2|questpro|pc overrides it
// (tests).
enum class Headset : uint8_t { Pc, Quest3, Quest3S, Quest2, QuestPro, OtherQuest };
[[nodiscard]] Headset DetectedHeadset();
// Runtime capability, independent of whether the saved profile requests SpaceWarp.
[[nodiscard]] bool SpaceWarpSupported();
[[nodiscard]] const char* HeadsetName(Headset headset);
// The Quest 3 class (Quest 3, 3S): a 120 Hz target; the rest of the Quests 90 Hz
[[nodiscard]] inline bool Headset120(Headset headset) { return headset == Headset::Quest3 || headset == Headset::Quest3S; }
// The defaults for this headset: Settings{} with the refresh rate, SpaceWarp, dynamic resolution, eye resolution
// and clocks chosen for its target rate (a key vr.cfg does not list takes these; a file is never rewritten)
[[nodiscard]] Settings DefaultSettings();
// The eye resolution (resolution_scale) recommended for this headset at its target rate, with dynamic resolution
// on below it; 0 on the PC (none recommended)
[[nodiscard]] float RecommendedResolutionScale();
[[nodiscard]] bool SettingAppliesAtStart(const std::string& key);
// How many of those were changed since this run began and so wait for a restart (the pause panel's "Restart to
// apply"): vr.cfg's values now against the file's as this run read it
[[nodiscard]] int PendingRestartSettings();
[[nodiscard]] bool GameCinema();
// The render thread draws a frame the game thread laid out with this cinema state (set before the
// frame begins; the renderer's picture, its eyes and the headset copy go by it).
void SetRenderCinema(bool cinema);
[[nodiscard]] bool RenderCinema();
// How many recentres were asked for (RequestRecenter) so far: the cinema screen is placed again
// on each.
[[nodiscard]] uint64_t RecentreCount();
// The cinema in 3D (Settings::CinemaDepth with stereo; the title and file select only with
// Settings::TitleStereo): both eyes are drawn.
[[nodiscard]] bool CinemaStereo();
// The cinema's screen plane: the game camera's distance to what it looks at, game units (game
// thread, at its camera update).
void NoteCinemaFocus(float distance);
// For a perspective draw with these view x and y scales (2n / (r - l), 2n / (t - b)) in the
// cinema's 3D, for the eye being drawn: when it is the game camera's own projection (the scene;
// NoteGameProjectionScales), the view-space x shift (game units) of the eye's camera, parallel to
// the other's,
// so the look-at distance is CinemaPictureShift() of the picture's width apart in the two eyes.
// The headset slides the pictures by that much on the screen (CinemaPictureShift), which puts
// the look-at distance on the screen: the 3DS's off-axis cameras, with every draw's projection
// left a plain one. False when no cinema eye is being drawn.
bool RenderCinemaEye(float viewScaleX, float viewScaleY, float* shift);
// The cinema's 3D: the share of the picture's width its two eyes' pictures are slid apart by on
// the screen (0 when flat).
[[nodiscard]] float CinemaPictureShift();
// The cinema's 3D: any other draw of the eye being drawn (flat ones, and perspective ones of
// another projection than the scene camera's: the title's logo and text) is moved by this much
// along the picture's width (of its 2 wide, rightwards) so the headset's slide puts it on the
// screen in both eyes, as the 3DS's 2D layer. False: not moved.
bool RenderCinemaFlatShift(float* ndc);

// The eye being drawn now (render thread): -1 none (the game's own, unshifted view), 0 left, 1
// right, kRenderBothEyes both at once (single-pass stereo: the left eye's offset in the draw's
// own uniforms, the right eye's in its stereo copy, side by side on the stereo atlas target, the
// kStereoAtlasRenderTargetNamespace). The draw bridge shifts perspective projections by the eye's
// offset; the scanout puts the right eye in the canvas's right half.
inline constexpr int kRenderBothEyes = 3;
inline constexpr uint64_t kStereoAtlasRenderTargetNamespace = 5U;
// The HUD panel's replay of the top screen's UI (eye 2), over a transparent target.
inline constexpr uint64_t kHudRenderTargetNamespace = 4U;
// ... and while a dialogue page is shown: a target of its own, fine enough for the page's letters to be read in the
// headset (kDialogueTargetWidth across the game's 400 pixels, whatever the picture's own resolution)
inline constexpr uint64_t kDialogueRenderTargetNamespace = 6U;
inline constexpr uint32_t kDialogueTargetWidth = 1792U;
void SetRenderEye(int eye);
[[nodiscard]] int RenderEye();
[[nodiscard]] bool RenderVertexLighting();   // Render thread, latched for both eyes
// The view-space x translation (game units) a perspective projection takes for the eye being
// drawn: 0 when none is.
[[nodiscard]] float RenderEyeShiftUnits();
// The same for an eye by number (0 left, 1 right) while a picture is drawn (single-pass stereo's
// right eye, kRenderBothEyes being drawn)
[[nodiscard]] float EyeShiftUnits(int eye);

// The latest located head (predicted for when the next game frame shows).
bool LatestHead(HeadState* out);
// The game camera followed this head for the frame being drawn now (title adapter, game thread).
void NoteAppliedPose(const Pose& head);
// The perspective frustum's half-angles for a picture of this aspect (width / height): the union
// of both eyes, widened on one axis to the picture's shape, scaled by Settings::FovScale. False
// until the headset's field of view is known.
bool FrustumHalfAngles(float pictureAspect, Fov* out);
// Each eye's own field of view (the headset's, or the fake headset's). False until it is known.
bool EyeFields(Fov out[2]);
// The picture is drawn over the union of both eyes' views (FrustumHalfAngles), of which each eye sees
// only its own: on the Quest 3 about two thirds of its half (each eye sees less towards the nose, and
// the union is widened to the picture's shape). EyeCrop says how much of that is left out:
//   0 none; 1 the scan-out (each eye's part of the canvas cut to its view; the headset told that
//   part with the eye's own field of view); 2 the eyes' drawing as well (each eye's draws scissored
// to its view). TRIAEVUM_VR_EYE_CROP; 2 by default, and 0 with the pictures copied to the headset
// (TRIAEVUM_VR_DIRECT=0), where the cut costs the Quest 3 about 1.2 GB of memory.
[[nodiscard]] int EyeCrop();
// The share of a picture drawn over `picture` that an eye with the field of view `eye` sees: from
// its left edge across and from its top edge down, share = {left, right, top, bottom}, each in
// [0, 1]. False (share the whole picture) when either is degenerate.
inline bool EyeShare(const Fov& picture, const Fov& eye, float share[4]) {
    share[0] = 0.0F, share[1] = 1.0F, share[2] = 0.0F, share[3] = 1.0F;
    const auto tangent = [](float angle) { return std::tan(angle); };
    const float left = tangent(picture.Left), right = tangent(picture.Right);
    const float up = tangent(picture.Up), down = tangent(picture.Down);
    if (!(right - left > 1.0e-4F) || !(up - down > 1.0e-4F)) return false;
    const float eyeLeft = tangent(eye.Left), eyeRight = tangent(eye.Right);
    const float eyeUp = tangent(eye.Up), eyeDown = tangent(eye.Down);
    if (!(eyeRight - eyeLeft > 1.0e-4F) || !(eyeUp - eyeDown > 1.0e-4F)) return false;
    const auto clamp01 = [](float v) { return v < 0.0F ? 0.0F : (v > 1.0F ? 1.0F : v); };
    share[0] = clamp01((eyeLeft - left) / (right - left));
    share[1] = clamp01((eyeRight - left) / (right - left));
    share[2] = clamp01((up - eyeUp) / (up - down));
    share[3] = clamp01((up - eyeDown) / (up - down));
    if (!(share[1] > share[0]) || !(share[3] > share[2])) {
        share[0] = 0.0F, share[1] = 1.0F, share[2] = 0.0F, share[3] = 1.0F;
        return false;
    }
    return true;
}
// The renderer drew a perspective frustum with these half-angles (title adapter, at the frustum).
void NoteAppliedFrustum(const Fov& frustum);
// What the game applied last (the guest frame now being run, or just run).
[[nodiscard]] AppliedView LastApplied();
// The view the picture being presented was drawn with: the game frame's own, captured when that
// frame was closed (the game thread runs ahead of the renderer, so LastApplied may already be a
// later frame's). The headset is told this pose, so its reprojection corrects exactly the head
// motion since. Until a frame sets it: LastApplied.
void SetPresentedView(const AppliedView& view);
[[nodiscard]] AppliedView PresentedView();
// The pose the game's camera stands for when it has no head in it: the last recentre's heading
// and centre (identity before one). Takes a pending recentre (any thread).
[[nodiscard]] Pose RecenterPose();
// World scale (Settings::WorldScale): your eye's height above the floor (metres) as measured at the
// last recentre from the headset's floor, or Settings::StandingEyeHeight without one (0 before any)
[[nodiscard]] float FloorEyeHeight();
// The game units a metre in use: the first-person view's world scale (SetWorldUnitsPerMetre: Link's
// eye height over FloorEyeHeight, the game thread's) or Settings::UnitsPerMetre
[[nodiscard]] float UnitsPerMetre();
void SetWorldUnitsPerMetre(float units);   // 0: none (Settings::UnitsPerMetre)
// The factor the game's frustum tangents are widened by for culling (1: none).
[[nodiscard]] float CullWideningScale();
// The frustum hook built the game's perspective with these view x and y scales (widened): the
// draw bridge narrows projections with exactly these scales back to the eyes' (render thread).
void NoteGameProjectionScales(float x, float y);
// For a perspective projection with these view x and y scales (the draw's, decoded): the factor
// to narrow it by for the eye being drawn, or 1 when it is not the game's widened projection.
[[nodiscard]] float RenderProjectionNarrowing(float x, float y);

// First person: the game thread found Link this frame and stands the camera at his eyes; his own
// model is then left out of the eyes' pictures (HidePlayerModel, render thread, eyes 0 and 1).
void SetPlayerModelHidden(bool hidden);
[[nodiscard]] bool HidePlayerModel();
// First person's hands (Majora's Mask VR's): Link's own model keeps only his hands and what they
// hold, placed at the controllers, so its draws (this CMB renderer's, the draws' temporal
// identity instance) stay in the eyes; mirrored hands (his left hand in the right controller)
// have their culling flipped.
void SetPlayerHands(uint64_t renderer, bool mirrored);
// The hands left out too (game thread: a cutscene seen from Link's eyes, which shows none of him): while set,
// PlayerHandsRenderer answers 0 and the whole of his model is hidden
void SetPlayerHandsHidden(bool hidden);
[[nodiscard]] uint64_t PlayerHandsRenderer();
[[nodiscard]] bool PlayerHandsMirrored();
// The Hover Boots' gold glow under his feet while he hovers: its own CMB renderer, drawn with his
// model, whose draws stay in the eyes too (0: none)
void SetPlayerHoverGlow(uint64_t renderer);
[[nodiscard]] uint64_t PlayerHoverGlow();
// The item Link holds up as he receives it (the game's two get-item model slots): their CMB renderers,
// drawn with his model, whose draws stay in the eyes too (0: none)
void SetPlayerGetItemModels(uint64_t first, uint64_t second);
[[nodiscard]] bool PlayerGetItemModel(uint64_t renderer);
// While a received item floats ahead of the eyes, the HUD panel (the get-item text box) is placed with it: fixed in
// the room along the same level heading, at the item's distance, its size scaled so that it looks as large as at
// hud_distance, following the eyes' position. The panel's canvas point Box (400x240 units: the text box's top
// centre) is put Pitch radians below level, the panel turned to face the eyes there.
struct ItemGetPanelAnchor {
    bool On = false;
    float Heading[2] = {0.0F, -1.0F};   // LOCAL x, z (level, unit length)
    float Pitch = 0.0F;                 // radians below level
    float Distance = 1.0F;              // metres
    float Box[2] = {200.0F, 120.0F};    // canvas units
};
void SetItemGetPanel(const ItemGetPanelAnchor& anchor);
bool ItemGetPanel(ItemGetPanelAnchor* out);
// The panel's pose (LOCAL) and size for eyes at `eye` (LOCAL, metres), the panel being hudSize (metres) at
// hud_distance
void ItemGetPanelPose(const ItemGetPanelAnchor& anchor, const float eye[3], const float hudSize[2], Pose* pose,
                      float size[2]);

// The latest located head for the renderer's late look: predicted for when a picture drawn now
// shows (the game's camera takes LatestHead, predicted further ahead: its frames show later).
bool LatestRenderHead(HeadState* out);
// The render thread is about to draw the eyes of a frame the game drew with `drawn`. With
// Settings::LateHead the eyes look from where the head is now (LatestRenderHead), as Majora's
// Mask VR draws them: each perspective draw's view is moved by the head's motion since the
// game's camera update (RenderHeadMotion), and the headset is told that pose (PresentedView),
// so its reprojection only corrects the little motion after. Otherwise the frame's own pose.
// Also sets each eye's offset (RenderEyeShiftUnits).
void BeginPresentedView(const AppliedView& drawn);
// The head's motion since the game's camera update, for the eye being drawn: a view-space rigid
// transform (row-major 3x4 for column vectors, game units) the draw bridge puts on perspective
// draws' world-to-view (their view rows and the WorldToView their effects read). False when no
// eye is being drawn or there is none.
bool RenderHeadMotion(float out[12]);
// Late hands: a controller's grip as the renderer's late look takes it (predicted for when a picture
// drawn now shows, as LatestRenderHead). False while it is not tracked.
bool LatestRenderHand(int hand, Pose* out);
// Whether that hand's controller was lost and found somewhere else since a sample of that time (HandSample::Time)
bool HandJumpedSince(int hand, double time);
// A hand's motion since its frame placed it (BeginPresentedView, from the drawn frame's DrawnHand and
// LatestRenderHand): a rigid transform of the game camera's view (row-major 3x4 for column vectors,
// game units) that the draw bridge puts on that hand's bone-palette matrices, before the head's motion.
// side 0: the bone of Link's left hand, 1: his right; 2 (kChainMotion) a fired hook's chain, still at the hook and
// with hand 1 at the hand. False when that hand is not moved.
inline constexpr int kChainMotion = 2;
bool RenderHandMotion(int side, float out[12]);
// The title's filter on a hand's late grip (render thread, once a picture and hand moved): the steadying it gave the
// frame's own (DrawnHand::Steadied).
using LateGripFilter = void (*)(const DrawnHand& hand, Pose* grip);
void SetLateGripFilter(LateGripFilter filter);
// Where the aim marker is for a picture: its place moved on with the grips that picture's hands were drawn at.
void AimMarkerInPicture(const AimMarker& marker, const AppliedView& picture, float out[3]);
// The title's late-hands filter (render thread, once a picture): given the picture's frame (its hands and their
// LateHandPair) and both hands' motions as worked out (valid[side] false: that hand not moved), it may change them
// - a motion it sets for a hand that had none is used as well. In a mirrored world the motions come mirrored too.
using LateHandsFilter = void (*)(const AppliedView& view, float motion[2][12], bool valid[2]);
void SetLateHandsFilter(LateHandsFilter filter);
// Tests (the fake headset): what the title does to a fake hand's samples (its scripted motions), applied to the
// render thread's late grips as well as to the game's.
struct HandSample;
using FakeHandTest = void (*)(int hand, HandSample* sample);
void SetFakeHandTest(FakeHandTest test);
// Diagnostics: TRIAEVUM_VR_HAND_STEADY_TRACE=1 - the draw bridge reports each hand's wrist point as the picture
// being drawn has it (the game camera's view, game units, after the late re-pose); one line per picture and hand,
// with the picture's sample alpha and the eye's view-space motion, to measure how still the hands are in the view.
[[nodiscard]] bool HandSteadyTrace();
void TraceRenderHand(int side, const float wrist[3]);

// A mirrored world (OoT3D's Master Quest, title adapter, game thread): the game mirrors its
// perspective projections across view x (diag(-1, 1, 1, 1)) after its view. Whatever the eyes
// add in view space ahead of that - the head's motion, each eye's offset, the cinema's eyes -
// would come out mirrored: the eyes swapped (depth inside out), turns and sideways leans reversed.
// While it is set, BeginPresentedView mirrors them first (the motion conjugated by view x's
// reflection, the offsets negated), so the mirror puts them back as the head made them.
void SetWorldMirrored(bool mirrored);
[[nodiscard]] bool WorldMirrored();

// The lower screen for the wrist panel: the game's latest display transfer of it, as the renderer
// keys its display images (render-target namespace, output physical address). Title adapter ->
// renderer.
void NoteLowerScreen(uint64_t renderTargetNamespace, uint32_t outputAddress);
bool LowerScreen(uint64_t* renderTargetNamespace, uint32_t* outputAddress);

// The head as the game camera takes it: relative to the last recenter (its heading and position;
// identity until one). The headset's layers keep the runtime's own space.
[[nodiscard]] Pose GameHead(const Pose& head);
// Makes where the head is now (its heading, not its pitch or roll, and its position) the game's
// forward and centre, from the next located head on (any thread).
void RequestRecenter();

// The Touch controllers (OpenXR actions, synced by the headset thread each headset frame).
enum ControllerButton : uint32_t {
    kControllerA = 1U << 0U,           // right hand
    kControllerB = 1U << 1U,
    kControllerX = 1U << 2U,           // left hand
    kControllerY = 1U << 3U,
    kControllerMenu = 1U << 4U,        // left hand's menu button
    kControllerLeftStick = 1U << 5U,   // thumbstick clicks
    kControllerRightStick = 1U << 6U,
};
struct ControllerState {
    uint32_t Buttons = 0;              // ControllerButton bits held
    float LeftStick[2] = {};           // x right, y up, -1 .. 1
    float RightStick[2] = {};
    float LeftTrigger = 0.0F, RightTrigger = 0.0F;   // 0 .. 1
    float LeftGrip = 0.0F, RightGrip = 0.0F;
    uint64_t Serial = 0;               // raised by each sync
};
// A menu the controllers drive (the settings window) is open: the HUD panel becomes the menu's
// panel, fixed in the room in front of the head (game thread, each frame).
void SetMenuOpen(bool open);
// ... and drawn on the cinema's flat screen, not the HUD panel (a flat cinema draws the UI on the
// picture: the Boss Challenge's list at Link's bed): the screen is then the menu's pointer target and
// no menu panel is placed (game thread, each frame). The same for a pause screen (SetPanelFixed) in a
// flat cinema: the file select's cards.
void SetMenuOnScreen(bool onScreen);
[[nodiscard]] bool MenuOnScreen();   // As last set
// A pause screen is open: the HUD panel (where it shows) is fixed in the room at the HUD's distance
// and width, ahead of where the head looked, while it is (its pointer then aims at a still target)
void SetPanelFixed(bool fixed);

// The latest synced controllers. False while the session is not focused or has none (the fake
// headset has none).
bool LatestControllers(ControllerState* out);

// Diagnostics: TRIAEVUM_VR_ORDER_TRACE=<count> logs that many game-thread events (camera
// updates, frame drawing, command-list submissions, frame tags) in their order, from
// TRIAEVUM_VR_ORDER_TRACE_AFTER seconds after the start on (default 15).
void TraceOrder(const char* what, uint64_t value);

// The presentation rate the game paces itself to in VR (Settings::HeadsetRate): the headset's
// refresh rate (90 until the headset reports it; the fake headset: TRIAEVUM_VR_FAKE_HZ, default
// 90), at most Settings::FrameRateCap. 0: not in VR or not paced to the headset.
[[nodiscard]] uint32_t PresentationRateHz();
// The render thread waits for the headset's next frame (the runtime's frame loop let it begin)
// before handing over a picture, so each headset frame gets one new picture and the two never
// drift apart. False (at once) without a running headset, or after 50 ms without a frame: pace
// as usual.
bool WaitForHeadsetFrame();
// Picture slots the render thread arrived too late for in WaitForHeadsetFrame, counted since the
// start (each one a picture period the headset showed the last picture again). The game's picture
// clock adds a period for each, so the game time of the pictures follows the slots they are shown in.
[[nodiscard]] uint64_t MissedPictureSlots();
// True while WaitForHeadsetFrame paces the render thread (a running headset, not the fake one).
[[nodiscard]] bool PacedByHeadsetFrames();
// The headset's newest frame: its count since the start and its predicted display time (OpenXR
// nanoseconds; 0 before the first). Pacing diagnostics only.
[[nodiscard]] uint64_t HeadsetFrameCount();
[[nodiscard]] int64_t HeadsetDisplayTimeNs();
// True when the render thread should submit its picture before WaitForHeadsetFrame rather than
// after it: a running headset that paces the game (not the fake one), unless
// TRIAEVUM_VR_SUBMIT_FIRST=0. The picture then reaches the GPU as soon as it is recorded, and the
// headset shows it on a beat counted from the frame it was submitted in that allows for the time
// it took to record (PictureDue).
[[nodiscard]] bool SubmitBeforeHeadsetWait();
// A view between two frames' views for an interpolated picture: the pose's rotation slerped and
// its position blended at alpha (0: a, 1: b); the rest is b's.
[[nodiscard]] AppliedView InterpolateView(const AppliedView& a, const AppliedView& b, float alpha);
// Statistics (logged every 10 s): the render thread drew a picture's eyes in this many seconds,
// an interpolated one or not.
void NoteEyesDrawn(double seconds, bool interpolated);
// The kind of sample the eyes are drawing now (the presentation scheduler's: 0 current, 1
// interpolated, 2 repeated), for TRIAEVUM_VR_BLACK_WATCH's log of black pictures
void NotePictureKind(int kind);
// The render thread's time per pass, logged with them: kind 0 the left eye (or the cinema's one
// picture), 1 the right eye, 2 the HUD panel's replay, 3 the game frame's native dependency pass
void NotePassDrawn(int kind, double seconds);
// The calling thread, for the headset's scheduler (XR_KHR_android_thread_settings on the Quest: the
// runtime puts the application's and renderer's main threads on its fast cores at a high priority):
// kind 0 the game's main thread, 1 the render thread, 2 the headset thread. Nothing elsewhere.
void RegisterPerformanceThread(int kind);

// The controllers' poses (first person's hands): each hand's grip pose in OpenXR's LOCAL space
// with its velocities, located by the headset thread for each headset frame's display time (the
// fake headset: TRIAEVUM_VR_FAKE_HANDS scripts them), and a short history for the gestures.
struct HandSample {
    Pose Grip;
    Pose Aim;                        // OpenXR's aim pose (-z the pointing ray), LOCAL space
    bool AimValid = false;
    float Velocity[3] = {};          // metres a second, LOCAL space
    float AngularVelocity[3] = {};   // radians a second
    double Time = 0.0;               // seconds (the display time; fake: since the start)
    bool Valid = false;
    bool VelocityValid = false;
    float Head[3] = {};              // the head at the same time, LOCAL space: what of a move is the hand's own
    bool HeadValid = false;
};
inline constexpr size_t kHandHistory = 96;
enum HandSide : int { kLeftHand = 0, kRightHand = 1 };
// The latest sample of a hand.
bool LatestHand(int hand, HandSample* out);

// Dynamic resolution (vr.cfg dynamic_resolution): when the GPU needs the time, the eyes' picture is
// drawn into a smaller part of its images and the headset is shown that part over the same field of
// view (the projection views' imageRect) - the images themselves never change size, so nothing is
// remade and a change costs nothing. A level is an index of kPictureScales: each side's share.
inline constexpr float kPictureScales[] = {1.0F, 0.95F, 0.90F, 0.85F, 0.80F, 0.75F};
inline constexpr int kPictureScaleCount = static_cast<int>(sizeof(kPictureScales) / sizeof(kPictureScales[0]));
// The level the next picture's eyes are drawn at (render thread, once a picture, before its eyes)
int NextPictureLevel();
// The share of each side the picture NextPictureLevel last chose is drawn at when it is not its level's own
// scale (the resolution test's sizes), else 0
[[nodiscard]] float PictureShareDrawn();

// Wall-clock tag for short headset performance samples during the Light Arrow reaction.
enum class GanonPhase : uint8_t { None, Burst, Fall, Grounded, Recovery };
void NoteGanonPhase(GanonPhase phase);

// The resolution test: dynamic resolution and the refresh rate held, the eyes drawn at fixed sizes in turn
// (absolute scales of the headset's recommended eye size: 0.70 .. 1.40 in steps of 0.10, those from half of
// this run's canvas up to the whole of it - resolution_scale - and the canvas itself), up and back down, about
// 4 s each with the first second not counted; one "TRIAEVUM_VR resolution test:" line a step (the GPU's time on
// a picture, the scene, Link's place, foveation, the rates, the clocks and what is readable of the heat), then
// everything as it was. Started from the VR menu (Performance > Tools) or TRIAEVUM_VR_RES_SWEEP; it begins once
// first-person play has been on screen with no menu for 3 s and stops early when a menu opens, the scene changes
// or play leaves the screen. Starting it again while it is armed or running stops it.
void StartResolutionTest(const char* from);
[[nodiscard]] bool ResolutionTestActive();   // Armed or running
// The game thread, each frame of first-person play while the test is active: where it is measured
void NoteResolutionTestPlace(int scene, int room, int age, float x, float y, float z);
// The render thread, once an eyes' picture: the draws given to the eyes (the scheduler's count, view culling
// done)
void NoteResolutionTestDraws(uint32_t draws);
// The small line shown on the HUD panel while the test is armed or running, and for a few seconds after it; false:
// nothing to show
bool ResolutionTestIndicator(std::string* text);
// The HUD panel's replay of the game's UI (eye 2) is about to draw from this game frame (the frame's last
// draw's submission id): the renderer draws the panel's image once a game frame, not once a picture
// (GfxRenderingAPIVulkan::VrHudWatch). Render thread.
void NoteHudGameFrame(uint64_t key) noexcept;
[[nodiscard]] uint64_t HudGameFrame() noexcept;
// A hand's samples newer than `after` seconds, oldest first, at most `max`: their count.
size_t HandHistory(int hand, double after, HandSample* out, size_t max);
// The dominant hand (Settings::LeftHanded): the sword, the items, the bow's string.
[[nodiscard]] inline int DominantHand() { return CurrentSettings().LeftHanded ? kLeftHand : kRightHand; }
// Vibrates a hand's controller: strength 0..1 (times Settings::Haptics) for `seconds` (Majora's
// Mask VR's pulses are 20 ms).
void HapticPulse(int hand, float strength, float seconds = 0.02F);

// Rotates v by quaternion q (x, y, z, w).
void Rotate(const float q[4], const float v[3], float out[3]);

} // namespace Fast::Vr
