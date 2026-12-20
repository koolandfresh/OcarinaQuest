// Text Shuffle: every message keeps its kind, and nobody's words are lost.
#undef NDEBUG
#include "../oot3d_vr_randomizer_babble.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
using namespace Oot3dA32Window::Randomizer;

namespace {
constexpr uint32_t File = 0x08000000;
struct Bus {
    std::vector<uint8_t> Bytes;
    std::map<uint32_t, uint32_t> Words;
    bool Read8(uint32_t at, uint8_t* to) { return at - File < Bytes.size() && (*to = Bytes[at - File], true); }
    bool Read32(uint32_t at, uint32_t* to) {
        if (const auto w = Words.find(at); w != Words.end()) return *to = w->second, true;
        return at - File + 4 <= Bytes.size() && (std::memcpy(to, &Bytes[at - File], 4), true);
    }
};
std::string Text(Bus& bus, uint32_t at, uint32_t length) { return std::string(reinterpret_cast<char*>(&bus.Bytes[at - File]), length); }
// What the message does besides being read
std::set<uint8_t> Kind(const std::string& text) {
    std::set<uint8_t> out;
    for (size_t i = 0; i + 1 < text.size();) {
        if (uint8_t(text[i]) != 0x7f) { ++i; continue; }
        const uint8_t c = uint8_t(text[i + 1]);
        if (!c) break;
        if (Babble::Does(c)) out.insert(c);
        i += 2 + Babble::Follows(c);
    }
    return out;
}
Bus Open(std::vector<uint8_t> file, uint32_t language) {
    Bus bus{std::move(file), {}};
    bus.Words = {{Babble::Archive, File}, {Babble::Entries, File + 16}, {Babble::Language, language}};
    return bus;
}
// A file of our own: plain ones, questions, ones which close by themselves and one which leads on
std::vector<uint8_t> Own() {
    std::vector<uint8_t> f(16 + 96 * 60);
    const auto word = [&](size_t at, uint32_t v) { std::memcpy(&f[at], &v, 4); };
    f[0] = 'Q', f[1] = 'M', word(8, 60);
    for (uint32_t i = 0; i < 60; ++i) {
        std::string t = "Words " + std::to_string(i);
        if (i % 4 == 1) t += std::string("\x7f\x1a\xff\xff\xff\xff", 6) + "Yes\x7f\x1cNo";
        if (i % 4 == 2) t += std::string("\x7f\x02\x20", 3);
        if (i == 59) t += std::string("\x7f\x03\x10\x00", 4);
        t += std::string("\x7f\x00", 2);
        word(16 + i * 96, i == 8 ? 0x401 : 0x1000 + i), word(16 + i * 96 + 32, uint32_t(f.size())), word(16 + i * 96 + 36, uint32_t(t.size()));
        f.insert(f.end(), t.begin(), t.end());
        while (f.size() % 4) f.push_back(0);
    }
    return f;
}
unsigned Check(Bus& bus, uint32_t seed, unsigned how) {
    Babble::Mixed mixed;
    uint32_t count = 0, slot = 0;
    assert(bus.Read32(File + 8, &count) && bus.Read32(Babble::Language, &slot));
    unsigned moved = 0;
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> own;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t id, at, length;
        assert(bus.Read32(File + 16 + i * 96, &id) && bus.Read32(File + 32 + i * 96 + slot * 8, &at) && bus.Read32(File + 36 + i * 96 + slot * 8, &length));
        own[id] = {at, length};
    }
    std::set<uint32_t> sources;
    for (const auto& [id, place] : own) {
        const uint32_t other = mixed.Of(bus, id, seed, how);
        if (!other) continue;
        ++moved;
        assert(sources.insert(other).second && own.contains(other));
        assert(how == Settings::TextsAll || (!Babble::Important(id) && !Babble::Important(other)));
        uint32_t text = 0, length = 0;
        assert(mixed.Words(bus, id, text, length) && text == File + own[other].first && length == own[other].second);
        assert(Kind(Text(bus, text, length)) == Kind(Text(bus, File + place.first, place.second)));
        assert(!Kind(Text(bus, text, length)).contains(3));
    }
    // The same seed says the same.
    Babble::Mixed again;
    for (const auto& [id, place] : own) assert(again.Of(bus, id, seed, how) == mixed.Of(bus, id, seed, how));
    return moved;
}
}

int main(int argc, char** argv) {
    auto own = Open(Own(), 2);
    for (uint32_t seed = 1; seed < 300; ++seed) for (const unsigned how : {1U, 2U}) assert(Check(own, seed, how) > 40);
    // Without a file nothing is said in other words.
    Bus none;
    Babble::Mixed mixed;
    uint32_t text = 1, length = 2;
    assert(!mixed.Of(none, 0x1001, 1, 1) && !mixed.Words(none, 0x1001, text, length) && text == 1 && length == 2);
    // The game's own file, when there is one at hand
    if (argc > 1) {
        std::ifstream in(argv[1], std::ios::binary);
        const std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), {});
        assert(file.size() > 16);
        for (const uint32_t language : {2U, 3U, 4U, 6U, 8U}) {
            auto bus = Open(file, language);
            std::printf("Language %u: %u of the messages change their words, %u with the important ones.\n", language, Check(bus, 5, 1), Check(bus, 5, 2));
        }
    }
    std::puts("Shuffled text passed.");
}
