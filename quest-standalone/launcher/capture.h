#pragma once
#include "fast/extension/pica_nri_shader_contract.h"
#include "fast/renderer3ds/pica_shader_source_identity.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <unistd.h>

namespace StandaloneCapture {
using Fast::Renderer3ds::IdentifyPicaShaderSource;
using Fast::Renderer3ds::PicaShaderSourceIdentity;
inline constexpr PicaShaderSourceIdentity Eye{0xd66d36b769beea1dULL,0xd7e7ef5cab4f85cdULL,5440};
inline constexpr PicaShaderSourceIdentity Game{0xfef59a980fee5b56ULL,0x404f1f5d45319b96ULL,5872};
inline std::atomic<int> location{-1};
inline std::atomic_flag claimed = ATOMIC_FLAG_INIT;

inline void scene(int id, int room) noexcept {
    location.store(id < 0 ? -1 : (id << 8) | (room & 255), std::memory_order_relaxed);
}

// Save both sources in a single transaction. Avoid file I/O on all other draws.
inline bool save(const std::filesystem::path& dir, std::string_view eye,
                 PicaShaderSourceIdentity expectedEye, PicaShaderSourceIdentity expectedGame) {
    if (IdentifyPicaShaderSource(eye) != expectedEye) return false;
    auto game = Fast::Extension::BuildPicaNriFragmentShaderVariant(eye);
    if (!game.Applied || IdentifyPicaShaderSource(game.Source) != expectedGame) return false;
    const int where = location.load(std::memory_order_relaxed);
    const auto dest = dir / "a03b981ac11f14b7.pair";
    std::filesystem::create_directories(dir);
    if (std::filesystem::is_regular_file(dest)) {
        std::ifstream existing(dest, std::ios::binary);
        std::string line;
        std::getline(existing, line);
        const std::string body((std::istreambuf_iterator<char>(existing)), {});
        if (line.starts_with("OQPAIR1 ") && body.size()==eye.size()+game.Source.size() &&
            body.starts_with(eye) && body.ends_with(game.Source)) return true;
    }
    const auto temp = dir / "a03b981ac11f14b7.part";
    auto* f = std::fopen(temp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fprintf(f,"OQPAIR1 %d %d %zu %zu\n",where < 0 ? -1 : where >> 8,
                           int(static_cast<int8_t>(where & 255)),eye.size(),game.Source.size()) > 0 &&
              std::fwrite(eye.data(),1,eye.size(),f)==eye.size() &&
              std::fwrite(game.Source.data(),1,game.Source.size(),f)==game.Source.size() &&
              std::fflush(f)==0 && ::fsync(fileno(f))==0;
    if (std::fclose(f)!=0) ok=false;
    if (!ok || std::rename(temp.c_str(),dest.c_str())!=0) {
        std::remove(temp.c_str());
        return false;
    }
    std::fprintf(stderr,"Standalone captured pipeline a03b981ac11f14b7 in scene %d room %d\n",
                 where < 0 ? -1 : where >> 8,int(static_cast<int8_t>(where & 255)));
    return true;
}

inline void observe(std::string_view source) noexcept {
    if (source.size()!=Eye.Size || claimed.test(std::memory_order_relaxed) ||
        IdentifyPicaShaderSource(source)!=Eye || claimed.test_and_set()) return;
    try {
        const char* folder=std::getenv("OQ_SHADER_CAPTURE");
        if (folder && *folder && save(folder,source,Eye,Game)) return;
    } catch (...) {}
    std::fprintf(stderr,"Standalone shader capture failed, will retry on next match\n");
    claimed.clear();
}
}
