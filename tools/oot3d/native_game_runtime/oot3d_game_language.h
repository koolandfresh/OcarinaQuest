#pragma once

#include "triaevum_title_adapter.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <utility>
#include <string>
#include <vector>

namespace Oot3dNativeGame {
struct GameLanguage {
  std::string Code;
  std::string Label;
  uint8_t SystemId;
};

// Reads the title's native menu/layout resources and populated message
// tables, not ROM filenames: OoT3D's menu archives and QM slots, MM3D's
// layout archives and GMSG files.
std::vector<GameLanguage>
DetectGameLanguages(const std::filesystem::path &romfs, uint64_t offset = 0,
                    uint64_t size = 0,
                    TitleAdapter title = TitleAdapter::Oot3dEur);
// OoT3D's own messages (rom:/message/<region>/*.qm, raw with their 0x7F control codes) whose ids
// fall in `ranges` (inclusive), in the language `code` (its first populated QM slot), else EU or
// US English: VR's pause panel takes the pause screen's item names and descriptions from them
// (0x700 + item id). Empty when there is no QM.
std::map<uint32_t, std::string>
ReadOot3dMessages(const std::filesystem::path &romfs, uint64_t offset, uint64_t size,
                  const std::string &code,
                  const std::vector<std::pair<uint32_t, uint32_t>> &ranges);
// A file of the RomFS image by its directory and name (e.g. "02_EU_ENGLISH", "common_bg01.ctxb"): its bytes,
// empty when absent or unreadable
std::vector<uint8_t> ReadOot3dRomFsFile(const std::filesystem::path &romfs, uint64_t offset, uint64_t size,
                                        const std::string &directory, const std::string &name);
nlohmann::json GameLanguageDocument(const std::vector<GameLanguage> &languages,
                                    const std::string &selected = "en");

// The language folders of the UI texture pack for a 3DS system language,
// most specific first: the native menu folders (rom:/menu/<folder>/, Europe
// before North America) and the pack's per-language family folder.
std::vector<std::string> UiTexturePackLanguageFolders(uint8_t systemLanguage);

class GameLanguageSettings {
public:
  GameLanguageSettings(std::filesystem::path path,
                       std::vector<GameLanguage> available);
  bool Select(const std::string &code);
  uint8_t SystemId() const;
  const std::vector<GameLanguage> &Available() const { return mAvailable; }
  const std::string &Selected() const { return mSelected; }
  const std::string &BootLanguage() const { return mBootLanguage; }
  const std::string &Error() const { return mError; }

private:
  std::filesystem::path mPath;
  std::vector<GameLanguage> mAvailable;
  std::string mSelected, mBootLanguage, mError;
};
} // namespace Oot3dNativeGame
