#include "triaevum_fatal_report.h"

#include <array>
#include <cstdlib>

namespace OcarinaQuest {
namespace {

// Options of scripted runs and tool modes (oot3d_native_game_bootstrap.cpp,
// RunOcarinaQuestToolMode): nobody is there to dismiss a dialog.
constexpr std::array<std::string_view, 16> kUnattendedOptions{
    "--input-timeline",
    "--frames",
    "--max-seconds",
    "--fixed-delta-seconds",
    "--graphics-settings-schedule",
    "--screenshot",
    "--screenshot-sequence",
    "--throughput-benchmark",
    "--scenario-auto-exit",
    "--convert-state",
    "--startup-check",
    "--product-info",
    "--game-language-info",
    "--prebuild-interior-sun",
    "--verify-title-plugin",
    "--audio-pcm-dump",
};

constexpr size_t kMessageLimit = 1500;

} // namespace

bool FatalDialogWanted(int argc, const char* const* argv, const char* noDialog) {
#if defined(__ANDROID__) || defined(__SWITCH__)
    (void)argc;
    (void)argv;
    (void)noDialog;
    return false;
#else
    if (noDialog != nullptr && *noDialog != '\0' && std::string_view(noDialog) != "0")
        return false;
    for (int index = 1; index < argc && argv != nullptr; ++index) {
        if (argv[index] == nullptr) continue;
        const std::string_view argument(argv[index]);
        for (const auto option : kUnattendedOptions)
            if (argument == option) return false;
    }
    return true;
#endif
}

bool FatalDialogWanted(int argc, const char* const* argv) {
    return FatalDialogWanted(argc, argv, std::getenv("TRIAEVUM_NO_FATAL_DIALOG"));
}

std::string FatalLine(std::string_view message) {
    std::string line(kFatalLinePrefix);
    for (const char character : message)
        line.push_back(character == '\n' || character == '\r' ? ' ' : character);
    return line;
}

std::string FatalDialogText(std::string_view message, std::string_view logDirectory) {
    std::string text(message.substr(0, kMessageLimit));
    if (message.size() > kMessageLimit) text += "...";
    if (!logDirectory.empty()) {
        text += "\n\nDetails were written to the log folder:\n";
        text += logDirectory;
    }
    text += "\n\nDiagnostics: include the most recent game log and early-errors.log when reporting this issue.";
    return text;
}

const char* NoHeadsetDialogTitle(bool graphicsFailed) {
    return graphicsFailed ? "OcarinaQuest could not start in VR" : "OcarinaQuest needs a VR headset";
}

std::string NoHeadsetDialogText(std::string_view reason, bool graphicsFailed) {
    constexpr size_t kReasonLimit = 300;
    std::string text = graphicsFailed
        ? "OcarinaQuest found your VR headset but could not start its picture, so it has closed.\n\n"
        : "OcarinaQuest could not find a VR headset, so it has closed.\n\n";
    text += "This game is played in VR only. It cannot be played on the monitor, and it has no keyboard, mouse or "
            "gamepad controls.\n\n";
    text += graphicsFailed
        ? "Restart your headset's PC connection (Virtual Desktop, Meta Quest Link or SteamVR), then open "
          "OcarinaQuest again."
        : "To play, turn on your headset and connect it to this PC with Virtual Desktop, Meta Quest Link or "
          "SteamVR. When the headset shows the PC connection, open OcarinaQuest again.";
    if (!reason.empty()) {
        text += "\n\nDetails: ";
        text += reason.substr(0, kReasonLimit);
        if (reason.size() > kReasonLimit) text += "...";
    }
    return text;
}

} // namespace OcarinaQuest
