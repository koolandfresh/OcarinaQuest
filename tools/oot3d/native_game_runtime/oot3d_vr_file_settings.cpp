// Every VR setting kept per save file: oot3d_vr_file_settings.h
#include "oot3d_vr_file_settings.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace Oot3dA32Window {
namespace {

constexpr int kFiles = 6;
// The file select's owner: +0x14 the slot chosen; the bank is Master Quest's while 0x587934 holds 0xBE and
// 0x587953 0xEF (as oot3d_vr_file_select.cpp reads them)
constexpr uint32_t kFileSelectOwner = 0x00504FA0U;
constexpr uint32_t kBankMark = 0x00587934U;
// The file in play: SaveContext (0x587958) +0x14DC the file's slot 0..2 (set by the file loader, not in the file),
// +0x0E Master Quest's file, +0x14E4 the game mode (0 play, 1 the title and its demo, 4 the Boss Challenge); the game
// state 0x5043E0 +0x100 its kind (3 play)
constexpr uint32_t kSave = 0x00587958U;
constexpr uint32_t kSaveSlot = kSave + 0x14DCU, kSaveMasterQuest = kSave + 0x0EU, kSaveGameMode = kSave + 0x14E4U;
constexpr uint32_t kGameState = 0x005043E0U;
constexpr const char *kAudioVolumeKey = "master_volume";
constexpr const char *kAudioMuteKey = "mute";

struct Cached {
    bool Read = false;
    bool Exists = false;
    Fast::Vr::Settings Values;
    std::map<std::string, std::string> Lines;
};

std::recursive_mutex gMutex;
std::filesystem::path gFolder;
bool gRecordRead = false;
int gInEffect = -1;                     // The file whose set vr.cfg holds
std::array<int, 2> gLastPlayed{-1, -1};   // The file played last in each bank (0 the game's, 1 Master Quest's)
int gShown = -1;                         // The panel's tab, -1 the file in effect
int gApplied = -1;                       // The loaded file whose set was last put in effect
int gLoaded = -1;                        // The file in play, -1 none (the title, the file select)
bool gStartSynced = false;
bool gFileSelectMq = false;
int gFileSelectSlot = 0;
std::array<Cached, kFiles> gCache;
std::function<bool(int *, bool *)> gAudioRead;
std::function<void(int, bool)> gAudioApply;

bool Enabled() {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_PER_FILE_SETTINGS");
        return value == nullptr || value[0] != '0';
    }();
    return on && Fast::Vr::Requested() && !gFolder.empty();
}

bool ValidFile(int file) { return file >= 0 && file < kFiles; }

const char *FileName(int file) {
    static const char *const kNames[kFiles] = {"File 1", "File 2", "File 3", "Master Quest File 1", "Master Quest File 2",
                                               "Master Quest File 3"};
    return ValidFile(file) ? kNames[file] : "no file";
}

std::filesystem::path SetPath(int file) {
    const std::string name = file < 3 ? "ocarinaquest_settings_normal_" + std::to_string(file + 1) + ".cfg"
                                      : "ocarinaquest_settings_mq_" + std::to_string(file - 2) + ".cfg";
    return gFolder / name;
}
std::filesystem::path RecordPath() { return gFolder / "ocarinaquest_settings.txt"; }

bool Exists(const std::filesystem::path &path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error);
}

std::string Trim(const std::string &text) {
    const size_t first = text.find_first_not_of(" \t\r");
    const size_t last = text.find_last_not_of(" \t\r");
    return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
}

// key = value lines, each key's first, comments left out
std::map<std::string, std::string> ReadLines(const std::filesystem::path &path) {
    std::map<std::string, std::string> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        out.emplace(Trim(line.substr(0, equals)), Trim(line.substr(equals + 1)));
    }
    return out;
}

std::string ReadText(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

bool WriteText(const std::filesystem::path &path, const std::string &text) {
    auto temporary = path;
    temporary += ".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) {
            std::fprintf(stderr, "TRIAEVUM_VR file settings: could not write %s\n", temporary.string().c_str());
            return false;
        }
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::fprintf(stderr, "TRIAEVUM_VR file settings: could not replace %s: %s\n", path.string().c_str(), error.message().c_str());
        return false;
    }
    return true;
}

// Every line of `key` in the file rewritten (added if missing), the rest kept
bool WriteKey(const std::filesystem::path &path, const std::string &key, const std::string &value) {
    std::istringstream in(ReadText(path));
    std::string text, line;
    bool replaced = false;
    while (std::getline(in, line)) {
        std::string body = line;
        const size_t hash = body.find('#');
        if (hash != std::string::npos) body.resize(hash);
        const size_t equals = body.find('=');
        if (equals != std::string::npos && Trim(body.substr(0, equals)) == key) {
            line = key + " = " + value;
            replaced = true;
        }
        text += line + "\n";
    }
    if (!replaced) text += key + " = " + value + "\n";
    return WriteText(path, text);
}

void Invalidate(int file) {
    if (ValidFile(file)) gCache[static_cast<size_t>(file)] = Cached{};
}

const Cached &Get(int file) {
    auto &c = gCache[static_cast<size_t>(file)];
    if (!c.Read) {
        c.Read = true;
        const auto path = SetPath(file);
        c.Exists = Exists(path);
        if (c.Exists) {
            c.Values = Fast::Vr::ReadSettingsFile(path.string());
            c.Lines = ReadLines(path);
        }
    }
    return c;
}

void ReadRecord() {
    if (gRecordRead) return;
    gRecordRead = true;
    const auto lines = ReadLines(RecordPath());
    const auto number = [&lines](const char *key) {
        const auto at = lines.find(key);
        const int value = at == lines.end() ? -1 : std::atoi(at->second.c_str());
        return ValidFile(value) ? value : -1;
    };
    gInEffect = number("in_effect");
    gLastPlayed[0] = number("last_played");
    gLastPlayed[1] = number("last_played_mq");
    if (gLastPlayed[0] >= 3) gLastPlayed[0] = -1;
    if (gLastPlayed[1] >= 0 && gLastPlayed[1] < 3) gLastPlayed[1] = -1;
}

void WriteRecord() {
    char text[512];
    std::snprintf(text, sizeof text,
                  "# OcarinaQuest: the save file whose own settings are in effect (vr.cfg holds them; 0..2 the files, 3..5\n"
                  "# Master Quest's, -1 none), and the file played last in each bank. Our own file: the saves are not changed.\n"
                  "in_effect=%d\nlast_played=%d\nlast_played_mq=%d\n",
                  gInEffect, gLastPlayed[0], gLastPlayed[1]);
    (void)WriteText(RecordPath(), text);
}

// The audio lines of a set: the audio settings' own now, else the file's own, else none
std::string AudioLines(int file, bool fromOwner) {
    int volume = -1;
    bool muted = false;
    if (fromOwner && gAudioRead && gAudioRead(&volume, &muted)) {
    } else if (ValidFile(file) && Get(file).Exists) {
        const auto &lines = Get(file).Lines;
        const auto v = lines.find(kAudioVolumeKey), m = lines.find(kAudioMuteKey);
        if (v != lines.end()) volume = std::atoi(v->second.c_str());
        if (m != lines.end()) muted = m->second != "0";
    } else if (gAudioRead) {
        (void)gAudioRead(&volume, &muted);
    }
    if (volume < 0) return {};
    return std::string("# The runtime's audio settings (not vr.cfg's)\n") + kAudioVolumeKey + " = " + std::to_string(volume) + "\n" +
           kAudioMuteKey + " = " + (muted ? "1" : "0") + "\n";
}

// A file's set made from vr.cfg as it is now (the settings in effect) and the audio settings' own values
void CopyInEffect(int file, const char *why) {
    if (!ValidFile(file)) return;
    (void)Fast::Vr::SavedSettings();   // vr.cfg read (and written, the first time) before it is copied
    const std::string config = ReadText(Fast::Vr::SettingsPath());
    if (config.empty()) {
        std::fprintf(stderr, "TRIAEVUM_VR file settings: vr.cfg (%s) could not be read: %s's set not written\n",
                     Fast::Vr::SettingsPath().c_str(), FileName(file));
        return;
    }
    std::string text = std::string("# OcarinaQuest: one save file's own settings, in vr.cfg's form. While this file is played, or was\n"
                                   "# played last, vr.cfg holds the same; the Options panel's File tabs change it.\n") +
                       config;
    if (!text.empty() && text.back() != '\n') text += '\n';
    text += AudioLines(file, true);
    if (WriteText(SetPath(file), text))
        std::fprintf(stderr, "TRIAEVUM_VR file settings: %s's set written (%s)\n", FileName(file), why);
    Invalidate(file);
}

void SyncStartLocked() {
    if (gStartSynced) return;
    gStartSynced = true;
    ReadRecord();
    std::fprintf(stderr, "TRIAEVUM_VR file settings: in effect %s, played last %d / Master Quest %d (%s)\n", FileName(gInEffect),
                 gLastPlayed[0], gLastPlayed[1], RecordPath().string().c_str());
    // vr.cfg changed while the game was closed (a tool, by hand): the change belongs to the file in effect
    if (ValidFile(gInEffect) && Exists(SetPath(gInEffect))) CopyInEffect(gInEffect, "taken from vr.cfg at start");
}

// A loaded file's set put in effect
void PutInEffect(int file) {
    ReadRecord();
    const int was = gInEffect;
    if (ValidFile(was) && was != file) CopyInEffect(was, "taken from vr.cfg before another file's set is put in effect");
    if (!Exists(SetPath(file))) {
        CopyInEffect(file, "no set of its own yet: a copy of the settings in effect");
    } else if (file == was) {
        CopyInEffect(file, "the file in effect loaded again: taken from vr.cfg");
    } else {
        auto lines = ReadLines(SetPath(file));
        // Older sets display Forward by default. Do not inherit Wrist from a different file.
        lines.try_emplace("riding_stamina", "forward");
        lines.try_emplace("grab_cue", "1");
        lines.try_emplace("fishing_reverse_reel", "0");
        lines.try_emplace("red_ganondorf_blood", "0");
        lines.try_emplace("field_enemies", "1");
        lines.try_emplace("cave_of_trials", "1");
        lines.try_emplace("king_zora_speed", "1");
        lines.try_emplace("dialogue_position", "above");
        lines.try_emplace("dialogue_opacity", "0.8");
        lines.try_emplace("dialogue_size", "1");
        lines.try_emplace("bottle_trigger", "0");
        lines.try_emplace("show_body", "0");
        lines.try_emplace("show_arms", "0");
#if defined(_WIN32)
        // A set from a version that had the lighting on by default: off once, as vr.cfg's own
        if (lines.find(Fast::Vr::kLightingChosenKey) == lines.end()) lines["vr_lighting"] = lines["vr_shadows"] = "0";
#endif
        (void)Fast::Vr::SavedSettings();
        const auto config = ReadLines(Fast::Vr::SettingsPath());
        int changed = 0;
        std::string waiting;
        for (const auto &[key, value] : lines) {
            // The texture pack, the music files and the 3D models are the device's, not a file's
            if (key == "hd_textures" || key == "music_2026" || key == "models_3d") continue;
#if defined(_WIN32)
            // These settings belong to the PC, including when loading old Quest files.
            if (key == "vr_grass" || key == "vr_reflections") continue;
#endif
            if (key == kAudioVolumeKey || key == kAudioMuteKey || !Fast::Vr::IsSettingKey(key)) continue;
            const auto now = config.find(key);
            if (now != config.end() && now->second == value) continue;
            if (!Fast::Vr::SetSetting(key, value)) continue;
            ++changed;
            if (Fast::Vr::SettingAppliesAtStart(key)) waiting += (waiting.empty() ? "" : ", ") + key;
        }
        // The audio settings' own two
        const auto v = lines.find(kAudioVolumeKey), m = lines.find(kAudioMuteKey);
        int volume = -1;
        bool muted = false;
        if (v != lines.end() && m != lines.end() && gAudioRead && gAudioApply && gAudioRead(&volume, &muted)) {
            const int wantVolume = std::clamp(std::atoi(v->second.c_str()), 0, 100);
            const bool wantMuted = m->second != "0";
            if (wantVolume != volume || wantMuted != muted) {
                gAudioApply(wantVolume, wantMuted);
                ++changed;
            }
        }
        std::fprintf(stderr, "TRIAEVUM_VR file settings: %s's set put in effect: %d setting%s changed%s%s\n", FileName(file), changed,
                     changed == 1 ? "" : "s", waiting.empty() ? "" : "; waiting for the next start: ", waiting.c_str());
        // vr.cfg now holds the file's values: the set taken back whole (a key it lacked gets the value in effect)
        CopyInEffect(file, "made whole from vr.cfg");
    }
    gInEffect = file;
    gLastPlayed[file >= 3 ? 1 : 0] = file;
    WriteRecord();
}

int ShownLocked() {
    if (!Enabled()) return -1;
    ReadRecord();
    return gShown >= 0 ? gShown : gInEffect;
}

bool LiveLocked(int shown) { return shown < 0 || shown == gInEffect; }

} // namespace

void SetVrFileSettingsFolder(const std::filesystem::path &folder) {
    std::scoped_lock lock(gMutex);
    if (folder == gFolder) return;
    gFolder = folder;
    gRecordRead = false, gStartSynced = false;
    for (int file = 0; file < kFiles; ++file) Invalidate(file);
}

void SetVrFileSettingsAudio(std::function<bool(int *, bool *)> read, std::function<void(int, bool)> apply) {
    std::scoped_lock lock(gMutex);
    gAudioRead = std::move(read);
    gAudioApply = std::move(apply);
}

void UpdateVrFileSettings(oot3d::recomp::a32::MemoryBus &memory) {
    std::scoped_lock lock(gMutex);
    if (!Enabled()) return;
    SyncStartLocked();
    // The file select's bank and chosen slot (for the panel's first tab outside play)
    uint8_t mark0 = 0U, mark1 = 0U;
    (void)memory.Read8(kBankMark, &mark0);
    (void)memory.Read8(kBankMark + 0x1FU, &mark1);
    gFileSelectMq = mark0 == 0xBEU && mark1 == 0xEFU;
    uint32_t slot = 0U;
    (void)memory.Read32(kFileSelectOwner + 0x14U, &slot);
    gFileSelectSlot = static_cast<int>(std::min(slot, 2U));
    // The file in play: from its first frame of play (its set put in effect then); none again at the title and the file
    // select; the Boss Challenge (mode 4) keeps it
    uint32_t game = 0U, mode = 1U, saveSlot = 3U;
    uint8_t kind = 0U, mq = 0U;
    if (memory.Read32(kGameState, &game) && game != 0U && memory.Read8(game + 0x100U, &kind) &&
        memory.Read32(kSaveGameMode, &mode)) {
        if (kind == 3U && mode == 0U && memory.Read32(kSaveSlot, &saveSlot) && saveSlot < 3U &&
            memory.Read8(kSaveMasterQuest, &mq)) {
            const int file = static_cast<int>(saveSlot) + (mq != 0U ? 3 : 0);
            if (file != gLoaded) std::fprintf(stderr, "TRIAEVUM_VR file settings: %s in play\n", FileName(file));
            gLoaded = file;
        } else if (mode == 1U || mode == 2U) {
            if (gLoaded >= 0) std::fprintf(stderr, "TRIAEVUM_VR file settings: %s left (game mode %u)\n", FileName(gLoaded), mode);
            gLoaded = -1;
        }
    }
    const int loaded = gLoaded;
    if (loaded != gApplied) {
        gApplied = loaded;
        if (ValidFile(loaded)) PutInEffect(loaded);
    }
}

int VrSettingsFileShown() {
    std::scoped_lock lock(gMutex);
    return ShownLocked();
}

int VrSettingsFileInEffect() {
    std::scoped_lock lock(gMutex);
    ReadRecord();
    return gInEffect;
}

void ShowVrSettingsFileForPanel() {
    std::scoped_lock lock(gMutex);
    if (!Enabled()) {
        gShown = -1;
        return;
    }
    ReadRecord();
    const int loaded = gLoaded;
    const char *why = "the file in play";
    if (ValidFile(loaded)) {
        gShown = loaded;
    } else {
        const int bank = gFileSelectMq ? 1 : 0;
        if (ValidFile(gLastPlayed[static_cast<size_t>(bank)])) {
            gShown = gLastPlayed[static_cast<size_t>(bank)], why = "the bank's file played last";
        } else {
            gShown = bank * 3 + gFileSelectSlot, why = "the file select's chosen file";
        }
    }
    Invalidate(gShown);   // Read again: a set may have been changed by hand meanwhile
    std::fprintf(stderr, "TRIAEVUM_VR file settings: the panel shows %s (%s; in effect: %s)\n", FileName(gShown), why,
                 FileName(gInEffect));
}

void ShowVrSettingsFile(int slot) {
    std::scoped_lock lock(gMutex);
    if (!Enabled() || slot < 0 || slot > 2) return;
    const int shown = ShownLocked();
    const int file = (shown >= 3 ? 3 : 0) + slot;
    gShown = file;
    Invalidate(file);
    std::fprintf(stderr, "TRIAEVUM_VR file settings: tab %s chosen (%s)\n", FileName(file),
                 file == gInEffect ? "in effect" : Exists(SetPath(file)) ? "its own set" : "no set yet: the settings in effect shown");
}

void ShowVrSettingsFileInEffect() {
    std::scoped_lock lock(gMutex);
    gShown = -1;
}

bool VrSettingsBankMasterQuest() { return VrSettingsFileShown() >= 3; }

bool VrShownSettingsLive() {
    std::scoped_lock lock(gMutex);
    return LiveLocked(ShownLocked());
}

void SyncVrSettingsInEffect() {
    std::scoped_lock lock(gMutex);
    if (!Enabled()) return;
    ReadRecord();
    if (ValidFile(gInEffect)) CopyInEffect(gInEffect, "a change in effect");
}

const Fast::Vr::Settings &VrShownSettings() {
    std::scoped_lock lock(gMutex);
    const int shown = ShownLocked();
    if (LiveLocked(shown)) return Fast::Vr::SavedSettings();
    const auto &c = Get(shown);
    return c.Exists ? c.Values : Fast::Vr::SavedSettings();
}

static bool SetFileSettingLocked(int shown, const std::string &key, const std::string &value, bool *live) {
    if (LiveLocked(shown)) {
        if (live != nullptr) *live = true;
        if (!Fast::Vr::SetSetting(key, value)) return false;
        if (ValidFile(shown)) CopyInEffect(shown, ("a change in effect: " + key).c_str());
        return true;
    }
    if (live != nullptr) *live = false;
    if (!Fast::Vr::IsSettingKey(key)) return false;
    if (!Exists(SetPath(shown))) {
        CopyInEffect(shown, "its first change: a copy of the settings in effect first");
        if (!Exists(SetPath(shown))) return false;
    }
    const bool ok = WriteKey(SetPath(shown), key, value);
    Invalidate(shown);
    std::fprintf(stderr, "TRIAEVUM_VR file settings: %s: %s = %s (its own set only; the game in effect is %s's)\n", FileName(shown),
                 key.c_str(), value.c_str(), FileName(gInEffect));
    return ok;
}

bool SetVrShownSetting(const std::string &key, const std::string &value, bool *live) {
    std::scoped_lock lock(gMutex);
    return SetFileSettingLocked(ShownLocked(), key, value, live);
}

bool SetVrNewFileCutscenes(int file, bool firstPerson) {
    if (!ValidFile(file)) return false;
    std::scoped_lock lock(gMutex);
    // The name entry has dropped the old slot's settings. Store the choice in the new
    // set now. PutInEffect applies it at the first frame of play, like a tab edit.
    if (Enabled()) ReadRecord();
    else file = -1;
    return SetFileSettingLocked(file, "first_person_cutscenes", firstPerson ? "1" : "0", nullptr);
}

bool SetVrNewFileContent(int file, bool expanded) {
    if (!ValidFile(file)) return false;
    std::scoped_lock lock(gMutex);
    if (Enabled()) ReadRecord();
    else file = -1;
    const char *value = expanded ? "1" : "0";
    return SetFileSettingLocked(file, "field_enemies", value, nullptr) && SetFileSettingLocked(file, "cave_of_trials", value, nullptr);
}

bool VrShownAudio(int *volume, bool *muted) {
    std::scoped_lock lock(gMutex);
    const int shown = ShownLocked();
    if (LiveLocked(shown)) return false;
    const auto &c = Get(shown);
    if (!c.Exists) return false;
    const auto v = c.Lines.find(kAudioVolumeKey), m = c.Lines.find(kAudioMuteKey);
    if (v == c.Lines.end() || m == c.Lines.end()) return false;
    *volume = std::clamp(std::atoi(v->second.c_str()), 0, 100);
    *muted = m->second != "0";
    return true;
}

bool SetVrShownAudio(int volume, bool muted) {
    std::scoped_lock lock(gMutex);
    const int shown = ShownLocked();
    if (LiveLocked(shown)) return false;
    if (!Exists(SetPath(shown))) CopyInEffect(shown, "its first change: a copy of the settings in effect first");
    bool ok = WriteKey(SetPath(shown), kAudioVolumeKey, std::to_string(std::clamp(volume, 0, 100)));
    ok = WriteKey(SetPath(shown), kAudioMuteKey, muted ? "1" : "0") && ok;
    Invalidate(shown);
    std::fprintf(stderr, "TRIAEVUM_VR file settings: %s: master volume %d%s (its own set only)\n", FileName(shown), volume,
                 muted ? ", muted" : "");
    return ok;
}

void NoteVrFileSettingsCopied(int from, int to) {
    std::scoped_lock lock(gMutex);
    if (!Enabled() || !ValidFile(from) || !ValidFile(to) || from == to) return;
    ReadRecord();
    if (from == gInEffect) CopyInEffect(from, "taken from vr.cfg before it is copied");
    std::error_code error;
    if (Exists(SetPath(from))) (void)WriteText(SetPath(to), ReadText(SetPath(from)));
    else std::filesystem::remove(SetPath(to), error);
    Invalidate(to);
    // The file in effect overwritten: vr.cfg holds no file's set now, the copy's is put in effect when it is loaded
    if (to == gInEffect) gInEffect = -1, WriteRecord();
    std::fprintf(stderr, "TRIAEVUM_VR file settings: %s copied to %s\n", FileName(from), FileName(to));
}

void NoteVrFileSettingsErased(int file) {
    std::scoped_lock lock(gMutex);
    if (!Enabled() || !ValidFile(file)) return;
    ReadRecord();
    std::error_code error;
    const bool had = std::filesystem::remove(SetPath(file), error);
    Invalidate(file);
    if (file == gInEffect) gInEffect = -1, WriteRecord();
    std::fprintf(stderr, "TRIAEVUM_VR file settings: %s erased or new: %s\n", FileName(file),
                 had ? "its set dropped (it starts from the settings in effect)" : "it had no set");
}

} // namespace Oot3dA32Window
