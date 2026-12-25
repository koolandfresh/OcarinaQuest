// The about bar's facts and the update check (oot3d_vr_about.h)
#include "oot3d_vr_about.h"

#include "oot3d_ocarinaquest_version.h"

#include <algorithm>
#include <atomic>
#include <cctype>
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
std::string AndroidUpdaterNotes();
bool AndroidUpdaterInstall();
#endif

namespace Oot3dA32Window {

namespace {

std::mutex gMutex;
VrUpdateStatus gStatus;
std::shared_ptr<const VrNotes> gNotes;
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

#if defined(_WIN32)
// The same for a text of any length, its escapes undone (UTF-8); "" for null
std::string JsonText(const std::string& body, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t at = body.find(needle);
    if (at == std::string::npos) return {};
    at = body.find_first_not_of(" \t\r\n:", at + needle.size());
    if (at == std::string::npos || body[at] != '"') return {};
    std::string out;
    const auto unit = [&body](size_t from) -> unsigned {
        return from + 4 <= body.size() ? static_cast<unsigned>(std::strtoul(body.substr(from, 4).c_str(), nullptr, 16)) : 0xFFFDU;
    };
    const auto append = [&out](unsigned c) {
        if (c < 0x80U) out += static_cast<char>(c);
        else if (c < 0x800U) out += static_cast<char>(0xC0U | (c >> 6)), out += static_cast<char>(0x80U | (c & 63U));
        else if (c < 0x10000U)
            out += static_cast<char>(0xE0U | (c >> 12)), out += static_cast<char>(0x80U | ((c >> 6) & 63U)), out += static_cast<char>(0x80U | (c & 63U));
        else
            out += static_cast<char>(0xF0U | (c >> 18)), out += static_cast<char>(0x80U | ((c >> 12) & 63U)),
                out += static_cast<char>(0x80U | ((c >> 6) & 63U)), out += static_cast<char>(0x80U | (c & 63U));
    };
    for (++at; at < body.size() && body[at] != '"'; ++at) {
        if (body[at] != '\\') { out += body[at]; continue; }
        if (++at >= body.size()) break;
        switch (body[at]) {
        case 'n': out += '\n'; break;
        case 'r': break;
        case 't': out += ' '; break;
        case 'b': case 'f': break;
        case 'u': {
            unsigned c = unit(at + 1);
            at += 4;
            if (c >= 0xD800U && c < 0xDC00U && at + 6 < body.size() && body[at + 1] == '\\' && body[at + 2] == 'u') {
                c = 0x10000U + ((c - 0xD800U) << 10) + ((unit(at + 3) - 0xDC00U) & 0x3FFU);
                at += 6;
            }
            append(c);
            break;
        }
        default: out += body[at]; break;
        }
    }
    return out;
}
#endif

void SetNotes(const std::string& markdown) {
    auto notes = std::make_shared<const VrNotes>(PlainNotes(markdown));
    std::lock_guard lock(gMutex);
    gNotes = std::move(notes);
}

// Markdown's marks within a line: pictures gone, a link its text, emphasis, code and HTML tags without their signs
std::string PlainLine(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size();) {
        const bool picture = in[i] == '!' && i + 1 < in.size() && in[i + 1] == '[';
        if (picture || in[i] == '[') {
            const size_t from = i + (picture ? 2 : 1), close = in.find("](", from);
            const size_t end = close == std::string::npos ? close : in.find(')', close);
            // A link's text may hold code marks but no other bracket
            if (end != std::string::npos && in.find('[', from) >= close) {
                if (!picture) out += PlainLine(in.substr(from, close - from));
                i = end + 1;
                continue;
            }
        }
        if (in[i] == '<') {
            const size_t end = in.find('>', i);
            if (end != std::string::npos && i + 1 < in.size() &&
                (std::isalpha(static_cast<unsigned char>(in[i + 1])) || in[i + 1] == '/' || in[i + 1] == '!')) {
                i = end + 1;
                continue;
            }
        }
        if (in[i] == '\\' && i + 1 < in.size() && std::ispunct(static_cast<unsigned char>(in[i + 1]))) {
            out += in[i + 1];
            i += 2;
            continue;
        }
        if (in[i] == '*' || in[i] == '`') { ++i; continue; }
        out += in[i++];
    }
    const size_t first = out.find_first_not_of(' '), last = out.find_last_not_of(' ');
    return first == std::string::npos ? std::string{} : out.substr(first, last - first + 1);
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
    // (available|0.2.0, downloading|42, failed|no internet ...); of the project's page only the latest notes are read
    const std::string repo = OCARINAQUEST_REPO;
    const std::wstring path = L"/repos/" + std::wstring(repo.begin(), repo.end()) + L"/releases/latest";
    int code = 0;
    std::string body;
    if (const char* fake = std::getenv("TRIAEVUM_VR_UPDATE_FAKE"); fake != nullptr) {
        const auto status = FromText(fake);
        if (status.State == VrUpdateState::Available && HttpGet(path.c_str(), &code, &body) && code == 200)
            SetNotes(JsonText(body, "body"));
        Set(status);
        std::fprintf(stderr, "TRIAEVUM_VR update check: test answer %s\n", fake);
        return;
    }
    // TRIAEVUM_VR_UPDATE_CHECK=0: none (tests without the network)
    if (const char* off = std::getenv("TRIAEVUM_VR_UPDATE_CHECK"); off != nullptr && off[0] == '0') {
        Set({VrUpdateState::Unavailable});
        std::fprintf(stderr, "TRIAEVUM_VR update check: off\n");
        return;
    }
    if (!HttpGet(path.c_str(), &code, &body) || code != 200) {
        // No network, a timeout, 404 (no release), 403 (rate limit): no answer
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
    if (status.State == VrUpdateState::Available) SetNotes(JsonText(body, "body"));
    std::fprintf(stderr, "TRIAEVUM_VR update check: latest %s, this build %s\n", latest.c_str(), OCARINAQUEST_VERSION);
    Set(status);
#else
    Set({VrUpdateState::Unavailable});
#endif
}

} // namespace

VrNotes PlainNotes(const std::string& markdown) {
    constexpr size_t kMost = 600;   // Lines
    VrNotes notes;
    bool code = false, inTable = false;
    size_t head = kMost;   // The place of a table's head, until a row of its own follows
    int leftOut = 0;   // The level of the heading whose section is left out
    for (size_t at = 0; at < markdown.size() && notes.size() < kMost;) {
        const size_t end = std::min(markdown.find('\n', at), markdown.size());
        std::string line = markdown.substr(at, end - at);
        at = end + 1;
        line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());
        const auto trim = [&line] { line.erase(0, std::min(line.find_first_not_of(" \t"), line.size())); };
        trim();
        if (line.rfind("```", 0) == 0) { code = !code; continue; }
        while (!line.empty() && line[0] == '>') line.erase(0, 1), trim();   // A quotation, or a notice
        if (line.empty() || line[0] != '|') inTable = false;
        if (line.empty() || line.rfind("[!", 0) == 0) continue;
        VrNoteLine note;
        if (!code && line[0] == '#') {
            const int level = static_cast<int>(std::min(line.find_first_not_of('#'), line.size()));
            note.What = VrNoteLine::Kind::Heading;
            note.Text = PlainLine(line.substr(static_cast<size_t>(level)));
            if (leftOut != 0 && level > leftOut) continue;
            // The files to download and their checksums: for the release's page, not for a reader here
            leftOut = note.Text.rfind("Download", 0) == 0 || note.Text.rfind("Checksum", 0) == 0 ? level : 0;
            if (leftOut != 0) continue;
        } else {
            if (leftOut != 0) continue;
            if (!code && line[0] == '|') {
                if (line.find_first_not_of("|-: ") == std::string::npos) continue;   // The rule under a table's head
                for (size_t from = 1; from < line.size();) {
                    const size_t bar = std::min(line.find('|', from), line.size());
                    const std::string cell = PlainLine(line.substr(from, bar - from));
                    if (!cell.empty()) note.Text += (note.Text.empty() ? "" : "  /  ") + cell;
                    from = bar + 1;
                }
                // A table of pictures: its head goes with them
                if (note.Text.empty() && head + 1 == notes.size()) notes.pop_back();
                head = !note.Text.empty() && !inTable ? notes.size() : kMost;
                inTable = true;
                if (!note.Text.empty()) notes.push_back(std::move(note));
                continue;
            } else if (!code && line.size() > 1 && (line[0] == '-' || line[0] == '*' || line[0] == '+') && line[1] == ' ') {
                note.What = VrNoteLine::Kind::Bullet;
                note.Text = PlainLine(line.substr(2));
            } else {
                note.Text = line.find_first_not_of("-*_ ") == std::string::npos ? std::string{} : PlainLine(line);
            }
        }
        if (!note.Text.empty()) notes.push_back(std::move(note));
    }
    // A heading left with nothing under it (a section of pictures) goes too
    for (size_t i = notes.size(); i-- > 0;)
        if (notes[i].What == VrNoteLine::Kind::Heading && i + 1 == notes.size()) notes.pop_back();
    return notes;
}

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
        const auto status = FromText(AndroidUpdaterStatus());
        if (status.State == VrUpdateState::Available && VrUpdateNotes() == nullptr) SetNotes(AndroidUpdaterNotes());
        Set(status);
    }
#endif
    std::lock_guard lock(gMutex);
    return gStatus;
}

std::shared_ptr<const VrNotes> VrUpdateNotes() {
    std::lock_guard lock(gMutex);
    return gNotes;
}

std::string VrUpdateLine(const VrUpdateStatus& status) {
    switch (status.State) {
    case VrUpdateState::Checking: return "Checking for updates...";
    case VrUpdateState::UpToDate: return "Up to date";
    case VrUpdateState::Available: return "Update available: v" + status.Version + " - select to see what's new";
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
