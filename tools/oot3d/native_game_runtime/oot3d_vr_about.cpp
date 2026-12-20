// The about bar's facts and the update check (oot3d_vr_about.h)
#include "oot3d_vr_about.h"

#include "oot3d_ocarinaquest_version.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#if defined(__ANDROID__)
// ports/android/runtime/android_host.cpp: org.triaevum.android.Updater's status() and install()
std::string AndroidUpdaterStatus();
bool AndroidUpdaterInstall();
#endif

namespace Oot3dA32Window {

namespace {

std::mutex gMutex;
VrUpdateStatus gStatus;
std::once_flag gStarted;

// "v1.2.3" or "1.2.3" -> "1.2.3"
std::string Bare(std::string tag) {
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);
    return tag;
}

// Leading digits of each dotted part; a missing part counts 0 ("1.10.0" > "1.9.2", "0.1-intro-dev" = 0.1)
int Compare(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        const auto part = [](const std::string& s, size_t& at) {
            long value = 0;
            int digits = 0;
            while (at < s.size() && s[at] >= '0' && s[at] <= '9' && digits < 8) value = value * 10 + (s[at++] - '0'), ++digits;
            while (at < s.size() && s[at] != '.') ++at;
            if (at < s.size()) ++at;
            return value;
        };
        const long p = part(a, i), q = part(b, j);
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

// The value of "key": "..." in a JSON answer (the first one; GitHub's answer has tag_name once, at the top)
std::string JsonString(const std::string& body, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t at = body.find(needle);
    if (at == std::string::npos) return {};
    at = body.find(':', at + needle.size());
    if (at == std::string::npos) return {};
    at = body.find('"', at);
    if (at == std::string::npos) return {};
    const size_t end = body.find('"', at + 1);
    return end == std::string::npos ? std::string{} : body.substr(at + 1, end - at - 1);
}

// Updater.status(): "<state>|<value>"
VrUpdateStatus FromText(const std::string& text) {
    const size_t bar = text.find('|');
    const std::string kind = text.substr(0, bar), value = bar == std::string::npos ? std::string{} : text.substr(bar + 1);
    VrUpdateStatus status;
    if (kind == "checking") status.State = VrUpdateState::Checking;
    else if (kind == "uptodate") status.State = VrUpdateState::UpToDate;
    else if (kind == "available") status.State = VrUpdateState::Available, status.Version = value;
    else if (kind == "downloading") status.State = VrUpdateState::Downloading, status.Percent = std::atoi(value.c_str());
    else if (kind == "installing") status.State = VrUpdateState::Installing;
    else if (kind == "confirm") status.State = VrUpdateState::Confirm;
    else if (kind == "installed") status.State = VrUpdateState::Installed;
    else if (kind == "failed") status.State = VrUpdateState::Failed, status.Detail = value;
    else if (kind == "cancelled") status.State = VrUpdateState::Cancelled;
    else if (kind == "unavailable") status.State = VrUpdateState::Unavailable;
    return status;
}

void Set(VrUpdateStatus status) {
    std::lock_guard lock(gMutex);
    gStatus = std::move(status);
}

#if defined(_WIN32)
// GET https://api.github.com/repos/<repo>/releases/latest through WinHTTP (loaded here: nothing to link); the
// status code and the body (at most 1 MB)
bool HttpGet(const wchar_t* path, int* code, std::string* body) {
    HMODULE http = LoadLibraryW(L"winhttp.dll");
    if (http == nullptr) return false;
    using Open = void*(WINAPI*)(const wchar_t*, DWORD, const wchar_t*, const wchar_t*, DWORD);
    using Connect = void*(WINAPI*)(void*, const wchar_t*, WORD, DWORD);
    using Request = void*(WINAPI*)(void*, const wchar_t*, const wchar_t*, const wchar_t*, const wchar_t*, const wchar_t**, DWORD);
    using Send = BOOL(WINAPI*)(void*, const wchar_t*, DWORD, void*, DWORD, DWORD, DWORD_PTR);
    using Receive = BOOL(WINAPI*)(void*, void*);
    using Query = BOOL(WINAPI*)(void*, DWORD, const wchar_t*, void*, DWORD*, DWORD*);
    using Read = BOOL(WINAPI*)(void*, void*, DWORD, DWORD*);
    using Timeouts = BOOL(WINAPI*)(void*, int, int, int, int);
    using Close = BOOL(WINAPI*)(void*);
    const auto open = reinterpret_cast<Open>(GetProcAddress(http, "WinHttpOpen"));
    const auto connect = reinterpret_cast<Connect>(GetProcAddress(http, "WinHttpConnect"));
    const auto request = reinterpret_cast<Request>(GetProcAddress(http, "WinHttpOpenRequest"));
    const auto send = reinterpret_cast<Send>(GetProcAddress(http, "WinHttpSendRequest"));
    const auto receive = reinterpret_cast<Receive>(GetProcAddress(http, "WinHttpReceiveResponse"));
    const auto query = reinterpret_cast<Query>(GetProcAddress(http, "WinHttpQueryHeaders"));
    const auto read = reinterpret_cast<Read>(GetProcAddress(http, "WinHttpReadData"));
    const auto timeouts = reinterpret_cast<Timeouts>(GetProcAddress(http, "WinHttpSetTimeouts"));
    const auto close = reinterpret_cast<Close>(GetProcAddress(http, "WinHttpCloseHandle"));
    if (!open || !connect || !request || !send || !receive || !query || !read || !timeouts || !close) return false;
    bool ok = false;
    void* session = open(L"OcarinaQuest-update-check", 0 /* default proxy */, nullptr, nullptr, 0);
    void* link = session ? connect(session, L"api.github.com", 443, 0) : nullptr;
    void* req = link ? request(link, L"GET", path, nullptr, nullptr, nullptr, 0x00800000 /* WINHTTP_FLAG_SECURE */) : nullptr;
    if (req != nullptr) {
        timeouts(req, 5000, 5000, 5000, 5000);
        const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
        if (send(req, headers, static_cast<DWORD>(-1), nullptr, 0, 0, 0) && receive(req, nullptr)) {
            DWORD status = 0, size = sizeof status;
            if (query(req, 19 /* STATUS_CODE */ | 0x20000000 /* FLAG_NUMBER */, nullptr, &status, &size, nullptr)) {
                *code = static_cast<int>(status);
                char buffer[8192];
                DWORD got = 0;
                while (read(req, buffer, sizeof buffer, &got) && got > 0 && body->size() < (1U << 20U)) body->append(buffer, got);
                ok = true;
            }
        }
    }
    if (req) close(req);
    if (link) close(link);
    if (session) close(session);
    return ok;
}
#endif

void Check() {
    Set({VrUpdateState::Checking});
#if defined(_WIN32)
    // TRIAEVUM_VR_UPDATE_FAKE="<state>|<value>": an answer as Android's Updater gives it, for the bar's pictures
    // (available|0.2.0, downloading|42, failed|no internet ...); nothing is fetched
    if (const char* fake = std::getenv("TRIAEVUM_VR_UPDATE_FAKE"); fake != nullptr) {
        Set(FromText(fake));
        std::fprintf(stderr, "TRIAEVUM_VR update check: test answer %s\n", fake);
        return;
    }
    // TRIAEVUM_VR_UPDATE_CHECK=0: none (tests without the network)
    if (const char* off = std::getenv("TRIAEVUM_VR_UPDATE_CHECK"); off != nullptr && off[0] == '0') {
        Set({VrUpdateState::Unavailable});
        std::fprintf(stderr, "TRIAEVUM_VR update check: off\n");
        return;
    }
    const std::string repo = OCARINAQUEST_REPO;
    const std::wstring path = L"/repos/" + std::wstring(repo.begin(), repo.end()) + L"/releases/latest";
    int code = 0;
    std::string body;
    if (!HttpGet(path.c_str(), &code, &body) || code != 200) {
        // No network, a timeout, 404 (the repository private, or no release yet), 403 (rate limit): no answer
        std::fprintf(stderr, "TRIAEVUM_VR update check: no answer (HTTP %d)\n", code);
        Set({VrUpdateState::Unavailable});
        return;
    }
    const std::string latest = Bare(JsonString(body, "tag_name"));
    if (latest.empty()) {
        Set({VrUpdateState::Unavailable});
        return;
    }
    VrUpdateStatus status;
    status.State = Compare(latest, OCARINAQUEST_VERSION) > 0 ? VrUpdateState::Available : VrUpdateState::UpToDate;
    status.Version = latest;
    std::fprintf(stderr, "TRIAEVUM_VR update check: latest %s, this build %s\n", latest.c_str(), OCARINAQUEST_VERSION);
    Set(status);
#else
    Set({VrUpdateState::Unavailable});
#endif
}

} // namespace

const char* OcarinaQuestVersion() { return OCARINAQUEST_VERSION; }
const char* OcarinaQuestRepoUrl() { return "github.com/" OCARINAQUEST_REPO; }

void StartVrUpdateCheck() {
#if defined(__ANDROID__)
    // The activity starts Updater's check as the app starts
#else
    std::call_once(gStarted, [] { std::thread(Check).detach(); });
#endif
}

VrUpdateStatus VrUpdate() {
#if defined(__ANDROID__)
    static auto last = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last >= std::chrono::milliseconds(250)) {
        last = now;
        Set(FromText(AndroidUpdaterStatus()));
    }
#endif
    std::lock_guard lock(gMutex);
    return gStatus;
}

std::string VrUpdateLine(const VrUpdateStatus& status) {
    switch (status.State) {
    case VrUpdateState::Checking: return "Checking for updates...";
    case VrUpdateState::UpToDate: return "Up to date";
    case VrUpdateState::Available:
#if defined(__ANDROID__)
        return "Update available: v" + status.Version + " - select to install";
#else
        return "Update available: v" + status.Version;
#endif
    case VrUpdateState::Downloading: return "Downloading the update: " + std::to_string(status.Percent) + "%";
    case VrUpdateState::Installing: return "Installing the update...";
    case VrUpdateState::Confirm: return "Confirm the install in the headset's dialog";
    case VrUpdateState::Installed: return "Update installed: restarting";
    case VrUpdateState::Failed: return "Update failed" + (status.Detail.empty() ? std::string{} : ": " + status.Detail);
    case VrUpdateState::Cancelled: return "Update cancelled";
    case VrUpdateState::Unavailable: return "Update check unavailable";
    default: return {};
    }
}

bool VrUpdateInstallable(const VrUpdateStatus& status) {
#if defined(__ANDROID__)
    return status.State == VrUpdateState::Available;
#else
    return status.State == VrUpdateState::Available && std::getenv("TRIAEVUM_VR_UPDATE_FAKE") != nullptr;   // Tests
#endif
}

bool StartVrUpdateInstall() {
#if defined(__ANDROID__)
    std::fprintf(stderr, "TRIAEVUM_VR update: install asked\n");
    return AndroidUpdaterInstall();
#else
    return false;
#endif
}

} // namespace Oot3dA32Window
