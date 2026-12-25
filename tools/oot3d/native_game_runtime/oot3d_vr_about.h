#pragma once

// The about bar's facts: the build's version, the project's page, and whether a newer release is out.
//
// The check asks GitHub's releases/latest of the project (OCARINAQUEST_REPO) once per start, on a thread of its own
// (PC: WinHTTP, loaded at run time; Android: org.triaevum.android.Updater, started by the activity), and never holds
// up the game: no network, a slow answer (5 s), a refusal (a private repository answers 404) or a rate limit leave
// it "unavailable". The request carries no token and a generic User-Agent.
//
// On Android a newer release's APK can be installed from the bar (TS2 VR's flow, Updater.java): downloaded into the
// app's files folder (updates/), handed to the system's PackageInstaller in a session, the system asking to confirm;
// the app is replaced (its data, the saves, stays: the same package and signing key) and started again by
// UpdateRelaunchReceiver (MY_PACKAGE_REPLACED). The PC build shows the release and where to get it.
//
// The same answer carries the release's notes (its "body", Markdown). They are turned into plain lines here, for the
// page the update line opens.

#include <memory>
#include <string>
#include <vector>

namespace Oot3dA32Window {

enum class VrUpdateState { Unknown, Checking, Unavailable, UpToDate, Available, Downloading, Installing, Confirm,
                           Installed, Failed, Cancelled };

struct VrUpdateStatus {
    VrUpdateState State = VrUpdateState::Unknown;
    std::string Version;   // Available: the release's version (no "v")
    int Percent = 0;       // Downloading
    std::string Detail;    // Failed: why
};

// The newer release's notes, a line of the text each: pictures, links' addresses and markup taken out
struct VrNoteLine {
    enum class Kind { Heading, Bullet, Body } What = Kind::Body;
    std::string Text;
};
using VrNotes = std::vector<VrNoteLine>;
VrNotes PlainNotes(const std::string& markdown);

const char* OcarinaQuestVersion();
const char* OcarinaQuestRepoUrl();   // "github.com/<owner>/<repo>"

// Starts the check (once per process; later calls do nothing)
void StartVrUpdateCheck();
// The last answer (cheap: polled at most every quarter second)
VrUpdateStatus VrUpdate();
// The update line's text ("" when there is nothing to say)
std::string VrUpdateLine(const VrUpdateStatus& status);
// The newer release's notes; null until they are known
std::shared_ptr<const VrNotes> VrUpdateNotes();
// A newer release can be installed from here (Android, Available)
bool VrUpdateInstallable(const VrUpdateStatus& status);
// Downloads and installs the newer release (Android); false when it cannot start
bool StartVrUpdateInstall();

} // namespace Oot3dA32Window
