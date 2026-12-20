// Award rules and the offer hook, without the game. check_award_rules.py runs
// the same rules against the game's own item code.
#include "../oot3d_vr_randomizer_files.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <map>
using namespace Oot3dA32Window::Randomizer;

constexpr uint32_t Save = 0x00587958, Play = 0x08000000, Link = 0x08010000, Giver = 0x08020000;

struct Bus {
    std::map<uint32_t, uint8_t> bytes;
    uint32_t fail = 0;
    template<class T> bool Get(uint32_t at, T* value) const {
        if (at == fail) return false;
        uint32_t result = 0;
        for (unsigned i = 0; i < sizeof(T); ++i) {
            const auto found = bytes.find(at + i);
            if (found == bytes.end()) return false;
            result |= uint32_t(found->second) << (8 * i);
        }
        *value = T(result);
        return true;
    }
    template<class T> void Put(uint32_t at, T value) {
        for (unsigned i = 0; i < sizeof(T); ++i) bytes[at + i] = uint8_t(uint32_t(value) >> (8 * i));
    }
    bool Read8(uint32_t at, uint8_t* value) const { return Get(at, value); }
    bool Read16(uint32_t at, uint16_t* value) const { return Get(at, value); }
    bool Read32(uint32_t at, uint32_t* value) const { return Get(at, value); }
};

static Inventory Empty() {
    Inventory save{};
    for (auto& item : save.Items) item = 0xff;
    save.HealthCapacity = 0x30;
    return save;
}

static void TestRules() {
    const auto none = Empty();
    for (const auto& upgrade : Upgrades) {
        auto save = none;
        const auto set = [&](unsigned level) {
            save = none;
            if (!level) return;
            switch (upgrade.Reward) {
            case ProgressiveHookshot: save.Items[9] = uint8_t(0x09 + level); break;
            case ProgressiveOcarina: save.Items[7] = uint8_t(6 + level); break;
            case ProgressiveStrength: save.Upgrades = level << 6; break;
            case ProgressiveBombBag: save.Upgrades = level << 3; break;
            case ProgressiveBow: save.Upgrades = level; break;
            case ProgressiveSlingshot: save.Upgrades = level << 14; break;
            case ProgressiveWallet: save.Upgrades = level << 12; break;
            case ProgressiveScale: save.Upgrades = level << 9; break;
            case ProgressiveSticks: save.Upgrades = (level + 1) << 17; break;
            case ProgressiveNuts: save.Upgrades = (level + 1) << 20; break;
            }
        };
        for (unsigned level = 0; level <= upgrade.Count(); ++level) {
            set(level);
            assert(Owned(save, upgrade.Reward) == level);
            assert(Resolve(save, upgrade.Reward) == upgrade.Levels[std::min(level, upgrade.Count() - 1)]);
            // Finding a lesser one later must not take the better one away.
            for (unsigned i = 0; i < upgrade.Count(); ++i) {
                const auto give = Resolve(save, upgrade.Levels[i]);
                if (upgrade.Levels[i] == 0x04 || upgrade.Levels[i] == 0x32) assert(give == upgrade.Levels[i]);
                else assert(give == upgrade.Levels[std::max(level, i + 1) - 1]);
            }
        }
    }
    // The first stick or nut is not an upgrade.
    auto save = none;
    save.Upgrades = 1U << 17 | 1U << 20;
    assert(Resolve(save, ProgressiveSticks) == 0x77 && Resolve(save, ProgressiveNuts) == 0x79);
    for (uint8_t ammo : {0x49, 0x4a, 0x4b, 0x01, 0x65, 0x66, 0x67, 0x68, 0x3c, 0x69}) {
        assert(Resolve(none, ammo) == BlueRupee);
        save.Upgrades = 1U | 1U << 3 | 1U << 14;
        assert(Resolve(save, ammo) == ammo);
    }
    // Four bottles, then none empty.
    save = none;
    for (unsigned slot = 18; slot < 22; ++slot) {
        for (uint8_t bottle : {0x0f, 0x14, 0x15}) assert(Resolve(save, bottle) == bottle);
        save.Items[slot] = 0x18;
    }
    for (uint8_t bottle : {0x0f, 0x14, 0x15}) assert(Resolve(save, bottle) == NoAward);
    assert(Resolve(save, 0x12) == BlueRupee);
    save.Items[20] = 0x14;
    assert(Resolve(save, 0x12) == 0x12 && Resolve(save, 0x0f) == NoAward);
    save.HealthCapacity = 0x130;
    for (uint8_t heart : {0x3d, 0x3e, 0x4f, 0x76}) assert(Resolve(save, heart) == heart);
    save.HealthCapacity = 0x140;
    for (uint8_t heart : {0x3d, 0x3e, 0x4f, 0x76}) assert(Resolve(save, heart) == BlueRupee);
    assert(Resolve(none, 0) == NoAward && Resolve(none, 0x7c) == NoAward && Resolve(none, RewardEnd) == NoAward);
    for (const auto& item : {Sword, Sling, Bombs, Boom, Bow, Hammer, Lens, IronBoots}) assert(Resolve(none, item) == item);
}

static void TestChecks() {
    // Every check which an actor can collect is found by its own actor only.
    unsigned found = 0;
    for (const auto& entry : Locations)
        for (bool mq : {false, true}) {
            if (entry.Bank != Both && (entry.Bank == MasterQuest) != mq) continue;
            const bool chest = entry.Kind == ChestSource, heart = entry.Kind == BossHeartSource;
            const auto actor = chest ? ChestActor : heart ? BossHeartActor : ItemActor;
            const int offered = chest ? -0x4c : heart ? entry.Flag : 0x3e;
            const auto* check = Identify(mq, entry.Scene, actor, heart ? 0 : entry.Flag, offered);
            if (entry.Kind == GiftSource || entry.Kind >= SongSource) continue;
            assert(check == &entry);
            assert(!Identify(mq, entry.Scene, actor, heart ? 0 : entry.Flag, -offered));
            assert(!Identify(mq, entry.Scene, 0x100, entry.Flag, offered));
            ++found;
        }
    assert(found > 400);
    // Dropped items, carry offers and scenes outside the table.
    assert(!Identify(false, 0x53, ItemActor, 0, 0x3e) && !Identify(false, 0x53, ItemActor, 4, 0));
    assert(!Identify(false, 0x153, ItemActor, 4, 0x3e) && !Identify(false, 0x53, ItemActor, 0x104, 0x3e));
}

static void TestOffers() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("vr-award-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directory(dir));
    const Name name{65, 66};
    Adventures.Open(dir);
    assert(Adventures.Store(0, 123456, name, DefaultPool | DungeonGear | ExtraChests));
    const auto world = Adventures[0].ForPlay(false);

    Bus start;
    const auto inventory = [](Bus& bus, const Inventory& save) {
        for (unsigned i = 0; i < 24; ++i) bus.Put(Save + 0x8c + i, save.Items[i]);
        bus.Put(Save + 0xb8, save.Upgrades);
        bus.Put(Save + 0x42, save.HealthCapacity);
    };
    start.Put(Save + 0x14e4, 0U);
    start.Put(Save + 0x14dc, 0U);
    start.Put(Save + 14, uint8_t(0));
    for (unsigned i = 0; i < name.size(); ++i) start.Put(Save + 0x1c + 2 * i, name[i]);
    inventory(start, Empty());
    const auto giver = [](Bus& bus, uint16_t scene, uint16_t id, uint16_t params, uint16_t flag) {
        bus.Put(Play + 0x104, scene);
        bus.Put(Giver, id);
        bus.Put(Giver + 0x1c, params);
        bus.Put(Giver + 0x1a8, flag);
    };
    // Every chest of the seed keeps what the room hook put in it. Nothing is
    // presented twice, and a file without a seed never reaches the rules.
    for (unsigned i = 0; i < world.Size(); ++i) {
        auto bus = start;
        auto owned = Empty();
        owned.Upgrades = 1U | 1U << 3 | 1U << 14;
        inventory(bus, owned);
        const auto params = Replace(world, Adventures[0].Items, world[i]);
        const uint32_t native = 0U - (params >> 5 & 127);
        giver(bus, world[i].Scene, ChestActor, params, 0);
        Awards awards;
        for (unsigned frame = 0; frame < 3; ++frame) {
            auto offered = native;
            assert(awards.Offer(bus, Giver, Play, offered) && offered == native);
            assert(!awards.Present(bus, Giver, Link));
        }
        bus.Put(Save + 0x14dc, 1U);
        auto offered = native;
        assert(awards.Offer(bus, Giver, Play, offered) && offered == native);
    }
    // Arrows without a bow, and a slingshot after a larger bullet bag.
    for (unsigned i = 0; i < world.Size(); ++i) {
        auto bus = start;
        giver(bus, world[i].Scene, ChestActor, uint16_t((world[i].Params & 0xf01f) | 0x4a << 5), 0);
        Awards awards;
        uint32_t offered = 0U - 0x4a;
        assert(awards.Offer(bus, Giver, Play, offered) && offered == 0U - BlueRupee);
        auto owned = Empty();
        owned.Upgrades = 2U << 14;
        inventory(bus, owned);
        offered = 0U - Sling;
        assert(awards.Offer(bus, Giver, Play, offered) && offered == 0U - 0x60);
        // No room: the chest stays shut until there is.
        for (unsigned slot = 18; slot < 22; ++slot) owned.Items[slot] = 0x18;
        inventory(bus, owned);
        offered = 0U - 0x0f;
        assert(!awards.Offer(bus, Giver, Play, offered));
        owned.Items[21] = 0xff;
        inventory(bus, owned);
        assert(awards.Offer(bus, Giver, Play, offered) && offered == 0U - 0x0f);
        // An unreadable inventory leaves the game's own award.
        bus.fail = Save + 0xb8;
        offered = 0U - 0x4a;
        assert(awards.Offer(bus, Giver, Play, offered) && offered == 0U - 0x4a);
    }
    // A freestanding item in no pool is the game's own, with or without a seed.
    auto bus = start;
    giver(bus, 0x5d, ItemActor, 6, 1);
    Awards awards;
    uint32_t offered = 0x3e;
    assert(awards.Offer(bus, Giver, Play, offered) && offered == 0x3e && !awards.Present(bus, Giver, Link));
    // With a reward it is replaced each frame and shown once when Link takes it.
    giver(bus, 0x53, ItemActor, 6, 4);
    const auto offer = [&] {
        offered = 0x3e;
        assert(awards.Offer(bus, Giver, Play, offered));
        return offered;
    };
    assert(offer() == 0x08 && offer() == 0x08);
    bus.Put(Link + 0x12ac, uint8_t(0x3e));
    assert(!awards.Present(bus, Giver, Link));
    bus.Put(Link + 0x12ac, uint8_t(0x08));
    assert(!awards.Present(bus, Giver + 0x1000, Link) && awards.Present(bus, Giver, Link));
    assert(!awards.Present(bus, Giver, Link));
    auto owned = Empty();
    for (uint8_t hook : {0x0a, 0x0b}) {
        owned.Items[9] = hook;
        inventory(bus, owned);
        assert(offer() == 0x09);
    }
    // Only for a file with a seed.
    bus.Put(Save + 0x14dc, 1U);
    assert(offer() == 0x3e && !awards.Present(bus, Giver, Link));
    fs::remove_all(dir);
}

// Answer check_award_rules.py. Each line holds the 24 item slots, the upgrades,
// the health capacity and the reward in hexadecimal.
static int Answer() {
    char items[49];
    unsigned upgrades, health, reward;
    while (std::scanf("%48s %x %x %x", items, &upgrades, &health, &reward) == 4) {
        Inventory save{{}, upgrades, uint16_t(health)};
        for (unsigned i = 0; i < 24; ++i) {
            const char digits[] = {items[2*i], items[2*i + 1], 0};
            save.Items[i] = uint8_t(std::strtoul(digits, nullptr, 16));
        }
        std::printf("%02x\n", unsigned(Resolve(save, uint8_t(reward))));
    }
    return 0;
}

int main(int argc, char**) {
    if (argc > 1) return Answer();
    // Read once, at the first offer.
#if defined(_WIN32)
    _putenv_s("TRIAEVUM_VR_TEST_AWARDS", "02005304=80");
#else
    setenv("TRIAEVUM_VR_TEST_AWARDS", "02005304=80", 1);
#endif
    TestRules();
    TestChecks();
    TestOffers();
    std::printf("Verified %u upgrades, %u checks and their offers.\n", unsigned(std::size(Upgrades)),
                unsigned(std::size(Locations)));
}
