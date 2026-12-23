// The full item pool in play. Wherever the game is about to give something, this asks
// which check it is and hands over the item placed there instead. Link takes an item
// in one of three ways: he is offered one and shows it, the game stores one straight
// into his inventory during a scene, or a Great Fairy changes his magic herself.
#pragma once
#include "oot3d_vr_randomizer_babble.h"
#include "oot3d_vr_randomizer_hints.h"
#include "oot3d_vr_randomizer_melodies.h"
#include "oot3d_vr_randomizer_rooms.h"
#include "oot3d_vr_randomizer_travel.h"

#include <future>
#include <bit>
#include <map>
#include <set>
#include <utility>

namespace Oot3dA32Window::Randomizer {

class Handover {
public:
    // Player's own test for an offered item, the message loader, the reader of its
    // text and the game's way of storing an item
    static constexpr uint32_t TakeItem = 0x00354894U, LoadMessage = 0x002cd2b4U, ReadMessage = 0x004bdf54U, StoreItem = 0x00376a78U;
    // Where an actor is made or updated, and where the game comes back from that
    // Each is the first instruction of a block: hooks run nowhere else.
    static constexpr uint32_t ActorRuns[] = {0x004615d8U, 0x004a332cU, 0x00452338U, 0x00461784U};
    static constexpr uint32_t ActorRan[] = {0x004615e8U, 0x004a333cU, 0x00452344U, 0x004617b4U};
    // Where the game asks whether an actor's object is loaded before it lets the actor start (each before the
    // first three of ActorRuns, the actor in r4)
    static constexpr uint32_t ActorWaits[] = {0x004615c0U, 0x004a3314U, 0x00452314U};
    // A loose item's draw, once its model has the actor's place and size (the actor in r4)
    static constexpr uint32_t ItemDraws = 0x0022b6fcU;
    // A loose item's start (the actor in r4): back from looking up its kind's object, the slot in r0; and before it
    // makes its model, that model's number within the object in r2
    static constexpr uint32_t ItemSlot = 0x001f6ca8U, ItemModel = 0x001f6cd0U;
    // Two steps of the game's own load which take items back, and where each ends
    static constexpr uint32_t LoadUndoes[] = {0x0044fd50U, 0x0044fdb4U, 0x0044fe00U, 0x0044fed8U};
    // An actor leaves an item behind.
    static constexpr uint32_t DropItem = 0x0036df58U;
    // Starts the time left for a trade
    static constexpr uint32_t StartTimer = 0x00371e6cU;
    // What an item which is left behind becomes for what Link has
    static constexpr uint32_t PickDrop = 0x0035e414U;
    // Whether Link can buy Bombchus, and the answer for what is sold out, which serves the randomizer's deals
    static constexpr uint32_t BuysChus = 0x00112e88U, BuysDeal = 0x001311c8U;
    // Where a thing on a shelf asks whether it has become another one
    static constexpr uint32_t ShelfChange = 0x003478d0U;
    // Where the game has gone through the text it was given
    static constexpr uint32_t MessageRead = 0x002cd58cU;
    // The randomizer's own guest memory: a page for a message's text, and one for an actor which
    // is nowhere, for what no one else gives
    static constexpr uint32_t Page = 0x06480000U, PageSize = 0x1000U, Giver = Page + PageSize, RegionSize = 2 * PageSize;

private:
    static constexpr uint32_t Save = Gates::Save, Rows = 0x0053b99cU, Shown = 0x002bc1dcU;
    static constexpr uint32_t PendingItem = 0x12acU, PendingActor = 0x12b0U;
    static constexpr uint32_t Row(uint8_t id) { return Rows + 6U * (id - 1U); }
    // One bit for each placed item, in the spare word of scenes 1 to 80
    static constexpr unsigned MostPlaced = 80 * 32;
    // The last of them are for goals: Ganon's Boss Key was given, and the hunt is over.
    static constexpr int KeyGoal = MostPlaced - 1, HuntGoal = MostPlaced - 2;
    static constexpr uint32_t FoundWord(unsigned index) { return Gates::SceneFlags(1 + index / 32, Gates::SpareFlags); }
    static constexpr uint32_t PiecesWord = Gates::SceneFlags(90, Gates::SpareFlags);
    static constexpr uint32_t TradesWord = Gates::SceneFlags(91, Gates::SpareFlags);
    static constexpr uint32_t NotesWord = Gates::SceneFlags(96, Gates::SpareFlags);
    // Silver rupees Link has found, four bits for each puzzle, in the spare words of scenes 92 to 94
    static constexpr uint32_t SilverWord(unsigned puzzle) { return Gates::SceneFlags(92 + puzzle / 8, Gates::SpareFlags); }

    struct Turn { uint32_t Actor = 0; int Index = -1; Award Gives{}; bool Done = false; };
    std::array<Turn, 16> offers{};
    unsigned nextOffer = 0;
    Turn taking{};
    bool saying = false;            // The text of what is being taken has not come yet
    std::map<int, Award> said;      // What each scene of this session gave
    int token = -1;                 // The Gold Skulltula whose message comes next
    std::string words;
    std::vector<uint8_t> owed;      // Items which the game has yet to store
    bool frozen = false;

    struct Lent { uint32_t At, Mask, Old; };
    struct Borrower { uint32_t Actor = 0; std::array<Lent, 9> Loans{}; unsigned Count = 0; bool Fairy = false; };
    std::array<Borrower, 4> borrowers{};
    unsigned borrowing = 0;

    // The game being played, with the registry's numbers beside its items
    const Adventure* game = nullptr;
    uint32_t seed = 0;
    bool master = false;
    Settings::Goals goals;
    unsigned quiet = 0;             // Frames for which Link has had his hands free
    int ending = 0;                 // The hunt's last save: frames so far, then -1 written, -2 done
    std::map<uint32_t, int> index;
    std::vector<uint8_t> areaOf;    // Of each placed item
    std::vector<Timesavers::Look> looks;        // The chest for each, where chests show what they hold
    Timesavers::Steps steps;
    Timesavers::Wearing wearing;
    bool welcomed = false;          // Rauru's gift was looked at
    Babble::Mixed mixed;            // Whose words each message says
    uint32_t source = 0, spoken = 0;
    Timesavers::Bonking bonking;
    Melodies::Set tunes;            // The songs of this game, and whether the tables still need them
    Melodies::Player melodies;
    bool retune = false;
    int silent = 0;
    uint16_t kicked = 0;            // The item whose draw number is turned round for a quick chest

    template<class Bus>
    bool Playing(Bus& bus) {
        uint8_t mq = 0;
        const auto* now = Active(bus, mq);
        if (!now || !now->Full()) return false;
        if (now == game && now->Seed == seed && areaOf.size() == now->Placed.Entries.size()) return true;
        Forget();
        game = now, seed = now->Seed, master = mq != 0;
        const auto& map = master ? Logic::MqMap : Logic::NormalMap;
        goals = Settings::GoalsOf(now->Rules, seed);
        for (unsigned i = 0; i < now->Placed.Entries.size() && i < unsigned(HuntGoal); ++i) {
            const auto place = Logic::PlaceCoded(map, now->Placed.Entries[i].Place);
            if (place < Logic::MaxPlaces) index[map.Places[place].Check] = int(i);
            areaOf.push_back(place < Logic::MaxPlaces ? Logic::UsualAreas(master)[map.Places[place].Region] : 0);
        }
        if (now->Rules[Settings::ChestLooks]) {
            const auto layout = now->Chosen(master);
            const Logic::Filler pool(Logic::OpenWorld(layout, seed), Logic::ShuffleOf(layout, seed), 1);
            for (unsigned i = 0; i < areaOf.size(); ++i) {
                const auto item = ItemAt(Passes(int(i)));
                const auto kind = Logic::Items[item].Kind;
                looks.push_back(kind == Logic::BossKeyItem || kind == Logic::GanonKeyItem ? Timesavers::Look::BossKey :
                                pool.IsMajor(item) || Promoted(item) ? Timesavers::Look::Large : Timesavers::Look::Small);
            }
        }
        prices = Logic::DealsOf(now->Rules, seed);
        tunes = Melodies::Draw(now->Rules, seed), retune = true;
        telling = std::async(std::launch::async, [layout = now->Chosen(master), number = seed, items = now->Placed] { return Hints::Tell(layout, number, items); }).share();
        goods.fill(Logic::Item::None);
        for (unsigned i = 0; i < map.PlaceCount; ++i) {
            const int slot = map.Places[i].Kind == Logic::ShopPlace ? Logic::ShopSlot(map.Places[i].Check) : -1;
            // Without Shopsanity the shops keep what the 3DS has, but for the Bombchus. There
            // it has no pack of five, and another price.
            if (slot < 0 || (!now->Rules[Settings::Shops] && slot / 8 != BombchuShop)) continue;
            const auto sold = index.find(map.Places[i].Check);
            goods[unsigned(slot)] = !now->Rules[Settings::Shops] ? map.Places[i].Holds : sold != index.end() ? ItemAt(sold->second) : uint16_t(Logic::Item::None);
        }
        return true;
    }
    int IndexOf(const Location* check) const {
        if (!check) return -1;
        const auto at = index.find(check->Id());
        return at == index.end() ? -1 : at->second;
    }
    int IndexOf(Source kind, uint8_t scene, uint8_t flag) const { return IndexOf(FindLocation(master, scene, flag, kind)); }
    uint16_t ItemAt(int i) const { return Logic::ItemCoded(game->Placed.Entries[unsigned(i)].Item); }

    template<class Bus>
    static bool Read(Bus& bus, Inventory& out) {
        for (unsigned i = 0; i < std::size(out.Items); ++i)
            if (!bus.Read8(Save + 0x8c + i, &out.Items[i])) return false;
        return bus.Read32(Save + 0xb8, &out.Upgrades) && bus.Read16(Save + 0x42, &out.HealthCapacity);
    }
    template<class Bus>
    Award AwardAt(Bus& bus, int i) const {
        Inventory save;
        return Read(bus, save) ? Settle(ItemAt(i), save, master, game->Rules[Settings::RingBossKey] != 0) : Award{};
    }

    // ---- Trade items ----

    // Link can own several. The game has one place for the child's and one for the
    // adult's, which holds the one he carries. A bit for each that he owns.
    struct Trade { uint8_t First, Last, Slot, Shift; };
    static constexpr Trade Trades[] = {{0x21, 0x2b, 23, 0}, {0x2d, 0x37, 22, 12}};
    static constexpr uint8_t SoldOut = 0x2c;
    static const Trade* TradeOf(uint8_t item) {
        for (const auto& trade : Trades) if (item >= trade.First && item <= trade.Last) return &trade;
        return nullptr;
    }
    static constexpr uint32_t TradeBit(const Trade& trade, uint8_t item) { return 1U << (trade.Shift + item - trade.First); }
    static constexpr uint32_t TradeMask(const Trade& trade) { return ((2U << (trade.Last - trade.First)) - 1U) << trade.Shift; }
    // Into the place itself and onto every button which shows it
    template<class Bus>
    static void Carry(Bus& bus, const Trade& trade, uint8_t item) {
        (void)bus.Write8(Save + 0x8c + trade.Slot, item);
        for (unsigned button = 0; button < 4; ++button) {
            uint8_t slot;
            if (!bus.Read8(Save + 0x85 + button, &slot) || slot != trade.Slot) continue;
            (void)bus.Write8(Save + 0x81 + button, item);
            if (item == 0xff) (void)bus.Write8(Save + 0x85 + button, 0xff);
        }
    }
    // No longer his. Another one takes its place.
    template<class Bus>
    static void Part(Bus& bus, uint8_t item) {
        const auto* trade = TradeOf(item);
        uint32_t owned;
        uint8_t now;
        if (!trade || !bus.Read32(TradesWord, &owned) || !bus.Read8(Save + 0x8c + trade->Slot, &now)) return;
        owned &= ~TradeBit(*trade, item);
        (void)bus.Write32(TradesWord, owned);
        if (now != item) return;
        const uint32_t left = (owned & TradeMask(*trade)) >> trade->Shift;
        Carry(bus, *trade, left ? uint8_t(trade->First + std::countr_zero(left)) : uint8_t(0xff));
    }
    bool Keeps() const {
        return game && (game->Rules[Settings::AdultTradeShuffle] || game->Rules[Settings::Interiors] || game->Rules[Settings::OverworldDoors]);
    }

    // ---- What an award does ----

    template<class Bus>
    static bool Set8(Bus& bus, uint32_t at, uint8_t value) { return bus.Write8(at, value); }
    template<class Bus>
    static void AddKeys(Bus& bus, uint8_t area, unsigned count) {
        uint8_t keys;
        const uint32_t at = Save + 0xd4 + area;
        // 0xff until the dungeon has had one
        if (bus.Read8(at, &keys)) (void)Set8(bus, at, uint8_t(std::min(99U, (keys == 0xff ? 0U : keys) + count)));
    }
    template<class Bus>
    static void AddGuide(Bus& bus, uint8_t area, uint8_t bit) {
        uint8_t has;
        if (bus.Read8(Save + 0xc0 + area, &has)) (void)Set8(bus, Save + 0xc0 + area, uint8_t(has | bit));
    }
    // Does what the game has no item for. Otherwise returns the item it should store.
    template<class Bus>
    uint8_t Apply(Bus& bus, const Award& award) {
        uint8_t value = 0;
        uint32_t word = 0;
        switch (award.Do) {
        case Effect::Row: return bus.Read8(Row(award.Id), &value) ? value : uint8_t(0xff);
        case Effect::Give: return award.Id;
        case Effect::Key:
            AddKeys(bus, award.Area, award.Count);
            if (award.Id & BossKeyBit) AddGuide(bus, award.Area, BossKeyBit);
            break;
        case Effect::Guide: AddGuide(bus, award.Area, award.Id); break;
        case Effect::Meter: {
            // As the fairies leave it. The game then raises the meter itself.
            const bool second = bus.Read8(Save + 0x4e, &value) && value;
            (void)Set8(bus, Save + (second ? 0x50 : 0x4e), 1);
            if (second) (void)Set8(bus, Save + 0x46, 0);
            (void)bus.Write16(Save + 0x1586, second ? 0x60 : 0x30);
            break;
        }
        case Effect::Defense: {
            uint16_t capacity;
            (void)Set8(bus, Save + 0x51, 1);
            (void)Set8(bus, Save + 0xe7, 20);
            if (bus.Read16(Save + 0x42, &capacity)) (void)bus.Write16(Save + 0x44, capacity);
            break;
        }
        case Effect::Fill:
            for (unsigned slot = 18; slot < 22; ++slot)
                if (bus.Read8(Save + 0x8c + slot, &value) && value == 0xff) { (void)Set8(bus, Save + 0x8c + slot, award.Id); break; }
            break;
        case Effect::Beans: {
            uint8_t count = 0;
            const bool first = bus.Read8(Save + 0x8c + 14, &value) && value != 0x10;
            if (!first) (void)bus.Read8(Save + 0xa6 + 14, &count);
            (void)Set8(bus, Save + 0x8c + 14, 0x10);
            (void)Set8(bus, Save + 0xa6 + 14, uint8_t(std::min(99U, unsigned(count) + award.Count)));
            break;
        }
        case Effect::Piece:
            if (bus.Read32(PiecesWord, &word)) (void)bus.Write32(PiecesWord, word + award.Count);
            break;
        case Effect::Note:
            if (bus.Read32(NotesWord, &word)) (void)bus.Write32(NotesWord, word | 1U << (award.Id % 5));
            break;
        case Effect::Purse:
            if (bus.Read32(Save + 0xb8, &word)) (void)bus.Write32(Save + 0xb8, word | 3U << 12);
            break;
        case Effect::Trap: frozen = true; break;
        case Effect::Silver: {
            const unsigned at = award.Area % 8 * 4, now = std::min(15U, Silvers(bus, award.Area) + award.Count);
            if (bus.Read32(SilverWord(award.Area), &word)) (void)bus.Write32(SilverWord(award.Area), (word & ~(15U << at)) | now << at);
            break;
        }
        case Effect::Health: {
            uint16_t most, has;
            if (bus.Read16(Save + 0x42, &most) && bus.Read16(Save + 0x44, &has))
                (void)bus.Write16(Save + 0x44, uint16_t(std::min<unsigned>(most, has + award.Count * 16U)));
            break;
        }
        }
        return 0xff;
    }
    template<class Bus>
    uint8_t TextOf(Bus& bus, const Award& award) const {
        uint8_t text = OwnWords;
        if (award.Do != Effect::Row) return award.Text;
        return bus.Read8(Row(award.Id) + 4, &text) ? text : OwnWords;
    }
    unsigned pieces = 0;            // With the one which is being shown
    void Say(const Award& award, uint8_t text) {
        words = award.Do != Effect::Row && text == OwnWords ? 
            Wording(award, pieces, award.Do == Effect::Silver ? Logic::SilversIn(master ? Logic::MqMap : Logic::NormalMap, award.Area) : goals.Key.Count) :
            std::string();
        // A map or a compass can know more.
        if (award.Do == Effect::Guide && words.size() > 2 && award.Id != BossKeyBit)
            if (const auto more = Hints::Guide(Told(), game->Rules, award.Area, award.Id == CompassBit); !more.empty())
                words = words.substr(0, words.size() - 2) + "\x7f\x01\x7f\x1c" + Hints::Message(std::string_view(more).substr(1));
    }
    void Log(const char* how, int i, const Award& award) const {
        const auto& map = master ? Logic::MqMap : Logic::NormalMap;
        const auto place = i < HuntGoal ? Logic::PlaceCoded(map, game->Placed.Entries[unsigned(i)].Place) : Logic::MaxPlaces;
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: %s: %s has %s (%u, %02X)\n", how, i >= HuntGoal ? "The goal" :
                     place < Logic::MaxPlaces ? Logic::Names[map.Places[place].Name] : "?", Logic::NameOf(award.Item),
                     unsigned(award.Do), unsigned(award.Id));
    }

    // ---- Hints ----

    // They take a moment to work out, so this starts with the game.
    std::shared_future<Hints::Tellings> telling;
    static constexpr uint16_t StoneActor = 0x1b9, CursedActor = 0x188;
    // The closest one of a kind, or 0
    template<class Bus>
    uint32_t Nearest(Bus& bus, uint16_t kind) const {
        uint32_t now = 0, player = 0, best = 0;
        if (!bus.Read32(0x005043e0U, &now) || !now || !bus.Read32(now + 0x20acU, &player) || !player) return 0;
        const auto at = [&](uint32_t actor, unsigned axis) {
            uint32_t word = 0;
            (void)bus.Read32(actor + 0x28U + 4U * axis, &word);
            return std::bit_cast<float>(word);
        };
        float least = 0;
        for (uint32_t list = 0; list < 12U; ++list) {
            uint32_t actor = 0;
            if (!bus.Read32(now + 0x209cU + 8U * list, &actor)) continue;
            for (unsigned guard = 0; actor && guard < 256; ++guard) {
                uint16_t id = 0;
                if (!bus.Read16(actor, &id)) break;
                if (id == kind) {
                    const float x = at(actor, 0) - at(player, 0), y = at(actor, 1) - at(player, 1), z = at(actor, 2) - at(player, 2), away = x * x + y * y + z * z;
                    if (!best || away < least) best = actor, least = away;
                }
                if (!bus.Read32(actor + 0x130U, &actor)) break;
            }
        }
        return least < 500.0F * 500.0F ? best : 0;
    }
    template<class Bus>
    std::string Hinted(Bus& bus, uint32_t text) {
        Hints::Asking asking{text};
        uint16_t params = 0;
        uint8_t grotto = 0;
        if (Hints::Unmasked(text) || (text > 0x400 && text <= 0x420)) {
            const unsigned how = game->Rules[Settings::StoneHints];
            if (how == Settings::StonesSilent) return {};
            if (Hints::Unmasked(text)) {
                // Without the mask, which the stone has already looked for
                uint32_t quest = 0;
                if (how == Settings::StonesMask || !bus.Read32(Save + 0xbcU, &quest) || (how == Settings::StonesAgony && !(quest & 0x00200000U))) return {};
                const uint32_t stone = Nearest(bus, StoneActor);
                if (!stone || !bus.Read16(stone + 0x1c, &params)) return {};
                asking.Who = params & 0xffU;
            } else asking.Who = text & 0xffU;
            (void)bus.Read8(Save + 0x151fU, &grotto);
            asking.Grotto = grotto & 0x1fU;
        }
        if (text >= 0x25 && text <= 0x27) {
            const uint32_t cursed = Nearest(bus, CursedActor);
            if (!cursed || !bus.Read16(cursed + 0x1c, &params) || params > 5) return {};
            asking.Who = params ? params * 10U : 100U;
        }
        return Hints::Answer(Told(), game->Chosen(master), seed, asking);
    }
    const Hints::Tellings& Told() const { return telling.get(); }

    // ---- Which check it is ----

    // What can be bought or won again after its first time
    static constexpr bool Stock(uint8_t id) {
        return (id >= 0x01 && id <= 0x03) || id == 0x07 || (id >= 0x10 && id <= 0x13) || id == 0x28 || id == 0x3c ||
               (id >= 0x48 && id <= 0x4e) || id == 0x50 || id == 0x55 || id == 0x56 || (id >= 0x61 && id <= 0x70) ||
               (id >= 0x72 && id <= 0x75);
    }
    // The business scrubs: what the check is called for what each would sell, what he says,
    // and what he asks for it
    static constexpr uint8_t ScrubKeys[] = {48, 49, 62, 51, 52, 55, 56, 57, 58, 119, 121};
    static constexpr uint16_t ScrubWords[] = {0x10a0, 0x10a1, 0x10a2, 0x10ca, 0x10cb, 0x10cc, 0x10cd, 0x10ce, 0x10cf, 0x10dc, 0x10dd};
    static constexpr uint8_t ScrubPrices[] = {20, 15, 10, 40, 50, 40, 70, 40, 40, 40, 40};
    template<class Bus>
    const Location* Scrub(Bus& bus, unsigned which) const {
        uint32_t now;
        uint16_t scene;
        uint8_t grotto = 0;
        if (which >= std::size(ScrubKeys) || !bus.Read32(0x005043e0U, &now) || !now || !bus.Read16(now + 0x104U, &scene)) return nullptr;
        if (scene == 62) {
            if (!bus.Read8(Save + 0x14f0U + 0x1cU + 0x13U, &grotto)) return nullptr;
            scene = 0xe0U | (grotto & 0x1fU);
        }
        return scene < 0x100 ? FindLocation(master, uint8_t(scene), ScrubKeys[which], ScrubSource) : nullptr;
    }
    unsigned ScrubPrice(const Location& at, unsigned which) const {
        switch (game->Rules[Settings::Scrubs]) {
        case 1: return 10;
        case 3: return ((game->Seed * 31U + at.Scene * 97U + at.Flag * 57U + 11U) * 2654435761U >> 16) % 100U;
        default: return ScrubPrices[which];
        }
    }
    // One of the cows, by where she stands
    template<class Bus>
    const Location* Cow(Bus& bus, uint8_t scene, uint32_t actor) const {
        uint8_t room = 0;
        uint32_t word = 0;
        (void)bus.Read8(actor + 3, &room), (void)bus.Read32(actor + 8, &word);
        const float x = std::bit_cast<float>(word);
        const bool second = scene == 62 ? room == 4 : scene == 54 ? x > -60.0F : scene == 76 && x < -125.0F;
        return FindLocation(master, scene, second ? 22 : 21, GiftSource);
    }
    // People's gifts. Most offer the item which names the check. The others depend on
    // who it is, or on what Link already owns.
    template<class Bus>
    const Location* Gift(Bus& bus, uint8_t scene, uint16_t id, uint32_t from, uint8_t item) const {
        constexpr uint16_t Stage = 0x1a2, SkullKid = 0x115;
        uint8_t key = item, at = scene;
        Source kind = GiftSource;
        uint32_t action = 0;
        uint16_t params = 0;
        (void)bus.Read16(from + 0x1c, &params);
        if (id == KeeperActor && scene != 51) {
            uint8_t chosen = 0;
            uint32_t shelf = 0;
            if (!bus.Read8(from + 0x2fa, &chosen) || chosen >= 8 || !bus.Read32(from + 0x2a4 + 4U * chosen, &shelf)) return nullptr;
            const auto at = shelves.find(shelf);
            return at != shelves.end() && prices[at->second] >= 0 ? ShopCheck(at->second) : nullptr;
        }
        if (id == ScrubActor) return Scrub(bus, params);
        if (id == CowActor) return item == 0x50 || item == 0x14 ? Cow(bus, scene, from) : nullptr;
        switch (scene) {
        case 51: kind = MaskSource; break;
        case 62:
            if (id != Stage) return nullptr;
            key = item == 0x77 || item == 0x78 ? 0x77 : item == 0x79 || item == 0x7a ? 0x7a : item;
            break;
        case 66: case 93:
            if (item == 0x30 || item == 0x31) key = 0x30;
            if (item == 0x60 || item == 0x7b) key = 0x60;
            break;
        case 73: {                                      // The loach's prize is told apart from a long fish's.
            uint8_t loach = 0;
            if (item == 0x55 && id == Angler && bus.Read8(Pond + 0x10, &loach) && loach) key = 0x56;
            break;
        }
        case 75: case 98: if (item == 0x33 || item == 0x34) key = 0x34; break;
        case 80: if (item == 0x45 || item == 0x46) key = (params & 0xff) == 3 ? 0x46 : 0x45; break;
        case 84:
            if (item == 0x56 || item == 0x3e) {
                uint8_t song = 0;
                if (!bus.Read8(from + 0xc3e, &song)) return nullptr;
                key = song < 5 ? uint8_t(101 + song) : song == 6 ? 118 : 62;
            }
            break;
        case 87: if (item == 0x0f) key = 0x15; break;
        case 91:
            if (item == 0x7b) key = 0x60;
            if (item == 0x3e && id == SkullKid && bus.Read32(from + 0x9ac, &action) && (action == 0x38a210U || action == 0x3945c4U)) key = 118;
            break;
        default: break;
        }
        return FindLocation(master, at, key, kind);
    }
    // What the game stores during a scene of its own
    template<class Bus>
    int Scene(Bus& bus, uint32_t back, uint32_t actor, uint8_t item) {
        if (item >= 0x5a && item <= 0x65) return IndexOf(SongSource, 255, uint8_t(32 + item - 0x5a));
        constexpr uint8_t boss[] = {8, 9, 10, 11, 12, 4, 5, 6, 7};
        if (item >= 0x66 && item <= 0x6e) return IndexOf(RewardSource, 255, boss[item - 0x66]);
        if (item == 0x71 && (back == 0x3ad274U || back == 0x3add6cU)) {
            uint16_t which;
            if (!bus.Read16(actor + 0x1c, &which)) return -1;
            return token = IndexOf(TokenSource, uint8_t((which >> 8) & 0x1f), uint8_t(which));
        }
        if (item == 0x12 && back == 0x328954U) return IndexOf(CutsceneSource, 255, 1);
        if (item == 0x07 && back == 0x31edf8U) return IndexOf(CutsceneSource, 255, 2);
        if (back == 0x201facU) return IndexOf(CutsceneSource, 255, item == 0x0d ? 16 : item == 0x05 ? 17 : 18);
        return -1;
    }
    // The same by what the scene says
    int Spoken(uint32_t text) const {
        constexpr std::pair<uint8_t, uint8_t> songs[] = {{0x73, 32}, {0x74, 33}, {0x75, 34}, {0x76, 35}, {0x77, 36}, {0x78, 37},
                                                         {0xd1, 40}, {0xd2, 39}, {0xd3, 41}, {0xd4, 38}, {0xd5, 42}, {0xd6, 43}};
        constexpr std::pair<uint8_t, uint8_t> rewards[] = {{0x3c, 9}, {0x3d, 10}, {0x3e, 8}, {0x3f, 11}, {0x40, 4}, {0x41, 12},
                                                           {0x80, 5}, {0x81, 6}, {0x82, 7}};
        constexpr std::pair<uint8_t, uint8_t> scenes[] = {{0x72, 1}, {0x4a, 2}, {0xae, 16}, {0xad, 17}, {0xaf, 18},
                                                          {0xdd, 19}, {0xe8, 20}, {0xe9, 21}};
        for (auto [id, flag] : songs) if (id == text) return IndexOf(SongSource, 255, flag);
        for (auto [id, flag] : rewards) if (id == text) return IndexOf(RewardSource, 255, flag);
        for (auto [id, flag] : scenes) if (id == text) return IndexOf(CutsceneSource, 255, flag);
        return text == 0xb4 || text == 0xb5 ? token : -1;
    }

    // ---- What a person believes that Link has ----

    template<class Bus>
    void Lend(Bus& bus, uint32_t at, uint32_t mask, uint32_t value) {
        auto& who = borrowers[borrowing - 1];
        uint32_t now;
        if (who.Count == who.Loans.size() || !bus.Read32(at, &now) || !bus.Write32(at, (now & ~mask) | (value & mask))) return;
        who.Loans[who.Count++] = {at, mask, now & mask};
    }
    template<class Bus>
    bool Found(Bus& bus, int i) const {
        uint32_t word = 0;
        return i >= 0 && bus.Read32(FoundWord(unsigned(i)), &word) && ((word >> (i % 32)) & 1U);
    }
    template<class Bus>
    void Keep(Bus& bus, int i) const {
        if (i >= 0) (void)Gates::Add(bus, FoundWord(unsigned(i)), 1U << (i % 32));
    }
    template<class Bus>
    void Repay(Bus& bus) {
        auto& who = borrowers[--borrowing];
        while (who.Count) {
            const auto& loan = who.Loans[--who.Count];
            uint32_t now;
            if (bus.Read32(loan.At, &now)) (void)bus.Write32(loan.At, (now & ~loan.Mask) | loan.Old);
        }
    }
    // Several people ask whether Link has an item when they mean whether they have
    // given it, or whether a dungeon is done. Each is told what is true of the check.
    template<class Bus>
    void Persuade(Bus& bus, uint16_t id, uint32_t actor) {
        const auto carries = [&](const Trade& trade, uint8_t item) {
            const uint32_t at = Save + 0x8c + trade.Slot, shift = 8U * (at & 3U);
            Lend(bus, at & ~3U, 0xffU << shift, uint32_t(item) << shift);
        };
        const auto tell = [&](int i, uint32_t at, uint32_t mask, uint32_t value) {
            if (i >= 0) Lend(bus, at, mask, Found(bus, i) ? value : 0);
        };
        const auto level = [&](int i, unsigned shift, unsigned lent) {
            if (i >= 0 && !Found(bus, i)) Lend(bus, Save + 0xb8, 7U << shift, lent << shift);
        };
        constexpr uint32_t Quest = Gates::QuestItems, Gear = Save + 0xb4, Forest = 1, Fire = 2, Water = 4;
        uint16_t params = 0;
        (void)bus.Read16(actor + 0x1c, &params);
        switch (id) {
        case KeeperActor: {                             // The mask salesman, who wants his share of a sale
            uint16_t sold = 0, paid = 0;
            if (params != 0xa) {
                Stock(bus, actor, params);
                break;
            }
            if (!bus.Read16(Save + 0xf0e, &sold) || !bus.Read16(Save + 0xefc, &paid)) break;
            for (unsigned mask = 0x800; mask >= 0x100; mask >>= 1)
                if (sold & mask) {
                    if (!(paid & (mask << 4))) carries(Trades[0], SoldOut);
                    break;
                }
            break;
        }
        case 0x163: {                                   // Fado waits in the woods for the odd potion
            uint16_t scene = 0;
            uint32_t owned = 0;
            if (play && bus.Read16(play + 0x104, &scene) && scene == 0x5b && bus.Read32(TradesWord, &owned) &&
                (owned & TradeBit(Trades[1], 0x31))) carries(Trades[1], 0x31);
        }
            [[fallthrough]];
        case 0x16d: case 0x146: case 0xd3:              // The Kokiri, Mido, Saria and the Deku Tree
            tell(IndexOf(RewardSource, 255, 5), Quest, Gates::Emerald, Gates::Emerald);
            tell(IndexOf(RewardSource, 255, 8), Quest, Forest, Forest);
            if (id == 0x146) tell(IndexOf(SongSource, 255, 40), Quest, 1U << 14, 1U << 14);
            break;
        case 0xe7: tell(IndexOf(SongSource, 255, 39), Quest, 1U << 13, 1U << 13); break;       // Malon
        case 0x153: tell(IndexOf(SongSource, 255, 43), Quest, 1U << 17, 1U << 17); break;      // The windmill's man
        case 0x12a: tell(IndexOf(GiftSource, 98, 84), Save + 0xb8, 7U << 6, 1U << 6); break;   // Darunia
        case 0x164: {                                                                           // King Zora
            const int i = IndexOf(GiftSource, 88, 45);
            if (i >= 0 && !Found(bus, i)) Lend(bus, Gear, 0x0400U << 16, 0), Lend(bus, Quest, Water, 0);
            break;
        }
        case 0x1ae: {
            const unsigned who = params & 0x1f;
            const int tunic = IndexOf(GiftSource, 98, 44);
            if (who == 2 && tunic >= 0 && !Found(bus, tunic)) Lend(bus, Gear, 0x0200U << 16, 0), Lend(bus, Quest, Fire, 0);
            // Biggoron's own mark of having forged the sword
            if (who == 1) tell(IndexOf(GiftSource, 96, 87), Save + 0x50, 0xffU << 16, 1U << 16);
            break;
        }
        case 0xc1:                                                                              // The shooting galleries
            level(IndexOf(GiftSource, 66, 48), 0, 1);
            level(IndexOf(GiftSource, 66, 96), 14, 1);
            break;
        case 0x138: level(IndexOf(GiftSource, 93, 48), 0, 1); break;                            // Horseback archery
        case 0x1a2:                                                                             // The theatre's judge
            level(IndexOf(GiftSource, 62, 119), 17, 1);
            level(IndexOf(GiftSource, 62, 122), 20, 1);
            break;
        case 0x14b:                                     // The bowling alley opens for whoever has explosives.
            Lend(bus, Save + 0xef0U, 0x20U, Bag(bus, 2) || (FreeChus() && Bag(bus, 8)) ? 0x20U : 0U);
            break;
        case Angler: Pool(bus, actor); break;
        case ScrubActor: {
            // His goods and his price are kept in a list of the game's. One of the randomizer's takes its place.
            const auto* check = Scrub(bus, params);
            uint32_t goods;
            if (IndexOf(check) < 0 || !bus.Read32(actor + 0x208, &goods) || goods < 0x5223e0U || goods >= 0x522490U) break;
            std::array<uint32_t, 4> row;
            for (unsigned k = 0; k < 4; ++k) if (!bus.Read32(goods + 4 * k, &row[k])) return;
            const bool once = params == 2 || params >= 9;       // The game marks these itself.
            row[0] = ScrubPrice(*check, params), row[2] = 0x189644U, row[3] = once ? row[3] : 0x112f90U;
            const uint32_t own = Page + 0x1800U + 16U * params;
            for (unsigned k = 0; k < 4; ++k) (void)bus.Write32(own + 4 * k, row[k]);
            (void)bus.Write32(actor + 0x208, own);
            break;
        }
        case CowActor: {
            uint16_t scene = 0;
            if (!play || !bus.Read16(play + 0x104, &scene) || scene > 0xff) break;
            // She asks for an empty bottle first, which this gift does not need.
            if (const int i = IndexOf(Cow(bus, uint8_t(scene), actor)); i >= 0 && !Found(bus, i))
                Lend(bus, Save + 0x9cU, 0xffU << 16, 0x14U << 16);
            break;
        }
        case 0x48: {                                                                            // Sheik in the Ice Cavern
            uint32_t chests = 0;
            uint16_t scene = 0;
            const int i = IndexOf(ChestSource, 9, 2);
            if (i >= 0 && play && bus.Read16(play + 0x104, &scene) && scene == 9 && bus.Read32(play + 0x2238, &chests))
                Lend(bus, Gear, 0x2000U << 16, chests & 4U ? 0x2000U << 16 : 0);
            break;
        }
        default: break;
        }
    }
    // She gives by setting Link's magic herself. Let her, and put it all back.
    static constexpr uint32_t FairyWaits = 0x003e756cU, FairyChooses = 0x00181174U, FairyGives = 0x00201c00U;
    template<class Bus>
    int FairyCheck(Bus& bus, uint32_t actor, uint16_t& type) const {
        uint16_t scene;
        return play && bus.Read16(play + 0x104, &scene) && scene == 0x3b && bus.Read16(actor + 0xd2c, &type) && type < 3 ?
               IndexOf(CutsceneSource, 255, uint8_t(19 + type)) : -1;
    }
    static constexpr uint32_t FairyFlag(unsigned type) { return Save + (type == 0 ? 0x4e : 0x4f + type); }
    template<class Bus>
    void Fairy(Bus& bus, uint32_t actor) {
        uint32_t action;
        uint16_t type;
        if (!bus.Read32(actor + 0x1a4, &action) || (action != FairyWaits && action != FairyChooses && action != FairyGives)) return;
        uint32_t now;
        // Only the first fairy answers a Link without magic, and one with a spell also
        // gives him some. Here each answers, and gives what is in her place alone.
        uint8_t magic = 0;
        (void)bus.Read8(Save + 0x4e, &magic);
        if (action == FairyWaits) return Lend(bus, Save + 0x4c, 0x00ff0000U, uint32_t(magic ? magic : 1) << 16);
        const int i = FairyCheck(bus, actor, type);
        if (i < 0) return Lend(bus, Save + 0x4c, 0x00ff0000U, uint32_t(magic) << 16);
        constexpr std::pair<uint32_t, uint32_t> whole[] = {{0x44, 0x00ff0000U}, {0x4c, 0x00ff0000U}, {0x50, 0x0000ffffU},
                                                           {0xe4, 0xff000000U}, {0x1584, 0xffff0000U}};
        for (auto [at, mask] : whole) if (bus.Read32(Save + at, &now)) Lend(bus, Save + at, mask, now);
        (void)bus.Write8(FairyFlag(type), Found(bus, i));
        borrowers[borrowing - 1].Fairy = true;
    }
    template<class Bus>
    void FairyGave(Bus& bus, uint32_t actor) {
        uint16_t type;
        uint8_t flag;
        const int i = FairyCheck(bus, actor, type);
        if (i < 0 || Found(bus, i) || !bus.Read8(FairyFlag(type), &flag) || !flag) return;
        fairy = i;
    }
    int fairy = -1;
    Borrower undone{};
    uint32_t play = 0;
    bool testing = false;

    // Tests: TRIAEVUM_VR_TEST_GRANT="<item number in hex>,..." gives Link each of these in
    // turn, as if an actor beside him had offered it. The first placed item is the check.
    template<class Process>
    bool Try(Process& process, const char*& list) {
        auto& bus = process.Memory();
        uint32_t now, from = 0;
        if (!*list || quiet < 90 || !bus.Read32(0x005043e0U, &now)) return false;
        for (unsigned kind = 3; kind < 12 && !from; ++kind) (void)bus.Read32(now + 0x209cU + 8 * kind, &from);
        if (!from) return false;
        quiet = 0;
        char* end = nullptr;
        const auto code = unsigned(std::strtoul(list, &end, 16));
        Inventory save;
        const auto item = Logic::ItemCoded(code);
        const auto award = item && Read(bus, save) ? Settle(item, save, master, false) : Award{};
        std::fprintf(stderr, "TRIAEVUM_VR randomizer test: %s (%u, %02X, text %02X, model %d)\n", Logic::NameOf(item), unsigned(award.Do),
                     unsigned(award.Id), unsigned(award.Text), int(award.Draw));
        list = *end ? end + 1 : end;
        if (award.Valid()) Hand(process, now, from, 0, award);
        return true;
    }
    // Tests: TRIAEVUM_VR_TEST_SAY="<message>,<message>..." (hex) shows one after the other.
    template<class Process>
    bool Recite(Process& process, const char*& list) {
        auto& bus = process.Memory();
        uint32_t now, open = 0;
        (void)bus.Read32(0x005c1878U + 0xf38U, &open);
        silent = open ? 0 : silent + 1;
        if (!*list || silent < 60 || quiet < 60 || !bus.Read32(0x005043e0U, &now)) return false;
        silent = 0;
        char* end = nullptr;
        const std::array<uint32_t, 3> message{now, uint32_t(std::strtoul(list, &end, 16)), 0};
        list = *end ? end + 1 : end;
        std::string error;
        (void)process.InvokeFunction(0x00367c7cU, message, 0x60000000U, &error);
        return true;
    }
    // Has this actor offer Link an item, from wherever it is.
    template<class Process>
    void Hand(Process& process, uint32_t now, uint32_t from, int i, const Award& award) {
        offers[nextOffer++ % offers.size()] = {from, i, award};
        auto state = process.PrimaryThreadState();
        state.r[0] = from, state.r[1] = now, state.r[2] = award.Do == Effect::Row ? award.Id : SpareRow;
        state.r[13] = (state.r[13] - 0x100U) & ~7U;
        state.vfp[0] = state.vfp[1] = std::bit_cast<uint32_t>(1.0e9F);
        std::string error;
        testing = true;
        (void)process.InvokeFunctionWithState(OfferItem, state, 0x60000000U, &error);
        testing = false;
    }

    // ---- Shops ----

    // What lies in the shops, by Logic::ShopSlot, or None for the game's own goods. Those
    // with a price are special deals from the item pool, which are sold once.
    static constexpr uint16_t KeeperActor = 0x3d, ShelfActor = 0x4;
    static constexpr uint32_t Holdings = 0x0053cc04U;
    static constexpr uint32_t ShopRows = 0x00524f50U, ShopRowSize = 0x30U, ShopLists = 0x0052d590U, KeeperObjects = 0x0052d4f4U,
                              DrawRows = 0x004d88c8U, Stocking = 0x001037dcU, SettingUp = 0x0014d5c8U;
    // Two of the game's rows which nothing else uses are made out to what needs its own,
    // just before a shelf reads them.
    static constexpr uint16_t DealRow = 0x13, ChuRow = 0x14, SoldRow = 0x26, SoldObject = 0x148;
    static constexpr int BombchuShop = 2;
    static constexpr uint16_t PlainQuestion = 9, SpareQuestion = 12;     // Steps of the keeper
    // Messages of the mask shop, read as the randomizer's words in every other one
    static constexpr uint16_t ShelfText = 0x70b0, ShelfQuestion = 0x70bc;
    std::array<uint16_t, Logic::ShopPlaces> goods{};
    std::array<int16_t, Logic::ShopPlaces> prices{};
    std::map<uint32_t, unsigned> shelves;       // The slot of each thing on a shelf
    std::map<uint32_t, uint16_t> paints;        // Rupee models which still need their colour
    uint32_t keeper = 0;                        // Who is putting his goods out, and how many are
    int shop = -1;
    unsigned out = 0;

    static constexpr int ShopOf(uint16_t type) { return type < 6 ? type : type == 7 || type == 8 ? type - 1 : -1; }
    const Location* ShopCheck(unsigned slot) const {
        return FindLocation(master, Logic::Shops[slot / 8].Scene, Logic::ShopFlag(slot), ShopSource);
    }
    static constexpr bool ChuPack(uint16_t item) {
        return item == Logic::Item::Buy_Bombchu_5 || item == Logic::Item::Buy_Bombchu_10 || item == Logic::Item::Buy_Bombchu_20;
    }
    // The game's row for what lies there, or -1 for its own choice
    template<class Bus>
    int ShopRow(Bus& bus, unsigned slot) const {
        if (!goods[slot]) return -1;
        if (prices[slot] >= 0) return Found(bus, IndexOf(ShopCheck(slot))) ? SoldRow : DealRow;
        if (ChuPack(goods[slot])) return ChuRow;
        const auto* ware = Logic::WareOf(goods[slot]);
        return ware ? ware->Row : -1;
    }
    // What a check is taken for before it is collected. An ice trap passes for
    // another item of this game: one of worth, unless the rules say otherwise.
    int Passes(int i) const {
        if (ItemAt(i) != Logic::Item::Ice_Trap) return i;
        const auto kind = game->Rules[Settings::TrapLook];
        const auto count = unsigned(game->Placed.Entries.size());
        for (unsigned n = 0, at = (unsigned(i) * 37U + seed) % count; n < count; ++n, at = (at + 1) % count) {
            const auto item = ItemAt(int(at));
            const auto& info = Logic::Items[item];
            if (!item || item == Logic::Item::Ice_Trap || info.Kind == Logic::ShopItem) continue;
            if (kind == Settings::TrapsAny || (kind == Settings::TrapsJunk ? Logic::Filler::Junkish(item) : info.Advances && info.Kind == Logic::PlainItem))
                return int(at);
        }
        return i;
    }
    // Lesser things which the rules put into large chests
    bool Promoted(uint16_t item) const {
        using namespace Logic::Item;
        const auto list = [&](unsigned k) { return game->Rules.Has(Settings::MinorChests, k); };
        switch (item) {
        case Bombchus: case Bombchus_5: case Bombchus_10: case Bombchus_20: return list(0);
        case Deku_Shield: case Hylian_Shield: return list(1);
        case Deku_Stick_Capacity: case Deku_Nut_Capacity: return list(2);
        default: return false;
        }
    }
    template<class Bus>
    Award Seen(Bus& bus, int i) const { return AwardAt(bus, Passes(i)); }
    template<class Bus>
    uint16_t DrawOf(Bus& bus, const Award& award) const {
        uint16_t draw = award.Draw;
        if (award.Do == Effect::Row && !bus.Read16(Row(award.Id) + 2, &draw)) return 1;
        const int signedDraw = int16_t(draw);
        return uint16_t(signedDraw < 0 ? -signedDraw : signedDraw ? signedDraw : 1);
    }
    // The object and the models of a row: two models and their animations
    struct Model { uint16_t Object = 0; std::array<int16_t, 4> Parts{}; };
    template<class Bus>
    Model ModelOf(Bus& bus, unsigned slot, int row) const {
        Model model;
        uint16_t word = 0;
        if (row != DealRow) {
            const uint32_t from = ShopRows + ShopRowSize * (row == ChuRow ? 0x15U : unsigned(row));
            (void)bus.Read16(from, &model.Object);
            for (unsigned k = 0; k < 4; ++k) if (bus.Read16(from + 2 + 2 * k, &word)) model.Parts[k] = int16_t(word);
            return model;
        }
        const uint32_t from = DrawRows + 6U * (DrawOf(bus, Seen(bus, IndexOf(ShopCheck(slot)))) - 1U);
        std::array<uint8_t, 4> parts{};
        (void)bus.Read16(from, &model.Object);
        for (unsigned k = 0; k < 4; ++k) (void)bus.Read8(from + 2 + k, &parts[k]);
        model.Parts = {int8_t(parts[0]), int8_t(parts[2]), int8_t(parts[1]), int8_t(parts[3])};
        return model;
    }
    template<class Bus>
    void MakeRow(Bus& bus, unsigned slot, int row) const {
        const auto model = ModelOf(bus, slot, row);
        const uint32_t at = ShopRows + ShopRowSize * unsigned(row);
        const bool chus = row == ChuRow;
        const auto* ware = chus ? Logic::WareOf(goods[slot]) : nullptr;
        const unsigned pack = goods[slot] == Logic::Item::Buy_Bombchu_5 ? 5 : goods[slot] == Logic::Item::Buy_Bombchu_10 ? 10 : 20;
        const auto half = [&](unsigned offset, unsigned value) { (void)bus.Write16(at + offset, uint16_t(value)); };
        half(0, model.Object);
        for (unsigned k = 0; k < 4; ++k) half(2 + 2 * k, uint16_t(model.Parts[k]));
        half(0x0a, chus ? ware->Price : unsigned(prices[slot]));
        half(0x0c, chus ? pack : 1);
        half(0x0e, ShelfText + slot % 8);
        half(0x10, ShelfQuestion + slot % 8);
        half(0x12, 0);
        const uint32_t words[] = {chus ? pack == 5 ? 0x6aU : pack == 10 ? 0x03U : 0x6bU : BlueRupee, chus ? BuysChus : BuysDeal, 0U, 0x00114c04U, 0U, 0U, 0U};
        for (unsigned k = 0; k < std::size(words); ++k) (void)bus.Write32(at + 0x14 + 4 * k, words[k]);
    }
    // The keeper puts his goods out from a list of the game's, which reads as the randomizer's meanwhile.
    template<class Bus>
    void Stock(Bus& bus, uint32_t actor, uint16_t type) {
        uint32_t action = 0;
        const int which = ShopOf(type);
        if (which < 0 || !bus.Read32(actor + 0x228, &action) || action != Stocking) return;
        keeper = actor, shop = which, out = 0;
        for (unsigned k = 0; k < 8; ++k)
            if (const int row = ShopRow(bus, unsigned(which) * 8 + k); row >= 0) Lend(bus, ShopLists + 64U * type + 8U * k, 0xffffU, uint32_t(row));
    }
    template<class Bus>
    void Shelf(Bus& bus, uint32_t actor, bool starts) {
        if (starts) {
            shelves.erase(actor), paints.erase(actor);
            if (!keeper || out >= 8) return;
            shelves[actor] = unsigned(shop) * 8 + out++;
        }
        const auto held = shelves.find(actor);
        uint32_t action = SettingUp;
        if (held == shelves.end() || !goods[held->second] || (!starts && !bus.Read32(actor + 0x1ac, &action)) || action != SettingUp) return;
        uint16_t row = 0;
        if (!bus.Read16(actor + 0x1c, &row) || (row != DealRow && row != ChuRow)) return;
        MakeRow(bus, held->second, row);
        if (row != DealRow) return;
        const auto draw = DrawOf(bus, Seen(bus, IndexOf(ShopCheck(held->second))));
        if (draw >= 109 && draw <= 114) paints[actor] = draw;
    }
    static constexpr uint32_t ShopObjects = Page + 0x1900U;
    // Rupees of every kind share one model. The game shows one of them by this call.
    template<class Process>
    bool Paint(Process& process) {
        auto& bus = process.Memory();
        for (auto at = paints.begin(); at != paints.end(); ++at) {
            uint32_t action = 0, model = 0;
            if (!bus.Read32(at->first + 0x1ac, &action) || action == SettingUp || !bus.Read32(at->first + 0x1e8, &model) || !model) continue;
            const std::array<uint32_t, 2> args{model, at->second - 1U};
            std::string error;
            (void)process.InvokeFunction(0x00369178U, args, 0x60000000U, &error);
            paints.erase(at);
            return true;
        }
        return false;
    }
    // What the shelf says. Empty if the game has its own words for it.
    template<class Bus>
    std::string ShelfWords(Bus& bus, uint32_t text) const {
        const bool question = text >= ShelfQuestion && text < ShelfQuestion + 8U;
        uint16_t scene = 0;
        if (shop < 0 || (!question && (text < ShelfText || text >= ShelfText + 8U)) || !play || !bus.Read16(play + 0x104, &scene) ||
            scene != Logic::Shops[unsigned(shop)].Scene) return {};
        const unsigned slot = unsigned(shop) * 8 + (text - (question ? ShelfQuestion : ShelfText));
        if (!goods[slot]) return {};
        if (ChuPack(goods[slot]))
            return Selling(goods[slot] == Logic::Item::Buy_Bombchu_5 ? "Bombchu (5 pieces)" : goods[slot] == Logic::Item::Buy_Bombchu_10 ?
                           "Bombchu (10 pieces)" : "Bombchu (20 pieces)", Logic::WareOf(goods[slot])->Price, false, question);
        if (prices[slot] < 0) return {};
        return Selling(Called(Seen(bus, IndexOf(ShopCheck(slot)))), unsigned(prices[slot]), true, question);
    }

    // ---- Things in rooms ----

    // A pot, crate or beehive whose check is not found yet leaves one item, and that is
    // made to carry the check. Items which lie about carry theirs from the start.
    struct Held { int Index = -1; uint16_t Id = 0; Rooms::Spot Spot{}; unsigned Bombs = 0, Rupees = 0; int Puzzle = -1; };
    Rooms rooms;
    std::map<uint32_t, Held> things;
    std::map<uint32_t, int> carriers;
    uint32_t busy = 0;              // The one whose step the game runs
    int falls = -1;                 // The check which the next item carries
    std::vector<int> gifts;         // Checks which nothing shows, to be handed over

    static constexpr uint32_t SilverCount = 0x00523c14U, SilverTaken = 0x001745acU;
    static constexpr uint8_t HeartPieceLook = 6, KeyLook = 0x11;

    // A loose item which stands for a thing with a model of its own (the one Link holds up) shows that model in
    // place of a heart piece, and so does a heart piece or a key which lies there by itself. As the item starts the
    // game looks up the object and the model of its kind in a table of its own (0x1f6c8c): there the item is told
    // the award's instead (ItemSlot, ItemModel). The object has to be loaded by then: the room's own list asks for
    // it (Models), and the item waits for it (Waits). Where it is not there, the item looks as before.
    static constexpr uint32_t ModelObjects = Page + 0x1940U, ItemUpdate = 0x0022b71cU;
    static constexpr unsigned ModelsMost = 6;       // No more objects than this are added to a room's
    // A held-up model's size as a loose item. The item itself keeps a heart piece's or a key's (0.03 of a larger
    // model), which its hover is worked out in each frame, so the model is made this much larger as it is drawn.
    static constexpr float ShapeScale = 0.3F, ShapeGrowth = ShapeScale / 0.03F;
    std::map<uint32_t, uint8_t> shapes;                             // The loose items which have such a model
    struct Shape { uint16_t Object = 0; uint8_t Model = 0, Draw = 0; };
    uint32_t shaped = 0;            // The loose item which starts with such a model
    uint8_t shapedDraw = 0, shapedSlot = 0, shapedModel = 0;
    std::map<uint32_t, uint16_t> tints;                             // Rupee models which still need their colour
    std::map<uint32_t, std::pair<uint32_t, uint8_t>> listed;        // A room's own list of objects, by its command

    int IndexOf(const Thing* thing) const { return IndexOf(Rooms::Check(master, thing)); }
    // The loose item which looks like the award, and gives it by itself. Any other is
    // shown as a heart piece, which waits for Link and is handed over with its text.
    static constexpr uint8_t Look(const Award& award) {
        if (award.Do != Effect::Row) return HeartPieceLook;
        switch (award.Id) {
        case 0x4c: return 0;
        case 0x4d: return 1;
        case 0x4e: return 2;
        case 0x48: return 3;
        case 0x01: return 4;
        case 0x49: return 8;
        case 0x4a: return 9;
        case 0x4b: return 10;
        case 0x56: return 0x13;
        case 0x55: return 0x14;
        default: return HeartPieceLook;
        }
    }
    template<class Bus>
    void Dress(Bus& bus, uint32_t now, uint32_t actor, int i) {
        const auto award = AwardAt(bus, i);
        uint16_t params;
        uint32_t player, at;
        if (!award.Valid() || !bus.Read16(actor + 0x1c, &params)) return;
        (void)bus.Write16(actor + 0x1c, uint16_t((params & 0x3f00) | Look(award)));
        carriers[actor] = i;
        if (Look(award) == HeartPieceLook) Wear(bus, now, actor, i, HeartPieceLook);
        // It would have been Link's at once, from where he may never get.
        if ((params & 0x8000) && bus.Read32(now + 0x20acU, &player) && player)
            for (unsigned k = 0; k < 12; k += 4)
                if (bus.Read32(player + 0x28 + k, &at)) (void)bus.Write32(actor + 0x28 + k, at), (void)bus.Write32(actor + 8 + k, at);
        if (Tracing()) Log("shown", i, award);
    }
    static bool Tracing() {
        static const bool on = std::getenv("TRIAEVUM_VR_TEST_THINGS") != nullptr;
        return on;
    }
    static constexpr bool HeartPiece(const Award& award) { return award.Do == Effect::Row && (award.Id == 0x3e || award.Id == 0x76); }
    // The model which shows a check that waits, as a loose item of this kind: none where the item is right as it is
    template<class Bus>
    Shape ShapeOf(Bus& bus, int i, uint8_t kind) const {
        const auto award = Seen(bus, i);
        if (!award.Valid() || HeartPiece(award) || (kind == KeyLook && award.Do == Effect::Key && award.Count == 1)) return {};
        Shape shape;
        const unsigned draw = DrawOf(bus, award);
        if (!bus.Read16(DrawRows + 6U * (draw - 1U), &shape.Object) || !bus.Read8(DrawRows + 6U * (draw - 1U) + 2U, &shape.Model) ||
            shape.Object < 2 || shape.Object > 0x1ff) return {};
        shape.Draw = uint8_t(draw);
        return shape;
    }
    // The slot of an object which the area has, loaded or still on its way (the game keeps the number below zero
    // until then), or -1
    template<class Bus>
    static int SlotOf(Bus& bus, uint32_t now, uint16_t object, bool* loaded = nullptr) {
        uint8_t count = 0;
        uint16_t id = 0;
        if (!bus.Read8(now + 0x3a58U, &count)) return -1;
        for (unsigned slot = 0; slot < count && slot < 19; ++slot) {
            if (!bus.Read16(now + 0x3a5cU + 0x80U * slot, &id) || (id != object && uint16_t(0U - id) != object)) continue;
            if (loaded) *loaded = id == object;
            return int(slot);
        }
        return -1;
    }
    template<class Bus>
    static bool Loaded(Bus& bus, uint32_t now, uint16_t object) {
        bool loaded = false;
        return SlotOf(bus, now, object, &loaded) >= 0 && loaded;
    }
    // The check which a loose item of the room stands for before its start has run, and the kind it will be: a
    // heart piece or key which lies there by itself, or a thing of the room which will be shown as a heart piece
    template<class Bus>
    int Lying(Bus& bus, uint32_t now, uint32_t actor, uint16_t params, uint8_t& kind) const {
        uint16_t scene = 0;
        kind = params & 0xff;
        if (const uint8_t flag = (params >> 8) & 0x3f; flag && (kind == HeartPieceLook || kind == KeyLook) && bus.Read16(now + 0x104, &scene) && scene <= 0xff)
            if (const int i = IndexOf(FreestandingSource, uint8_t(scene), flag); i >= 0) return Found(bus, i) ? -1 : i;
        const int i = IndexOf(Rooms::ThingAt(master, rooms.Find(bus, now, actor)));
        if (i < 0 || Found(bus, i) || Look(AwardAt(bus, i)) != HeartPieceLook) return -1;
        kind = HeartPieceLook;
        return i;
    }
    // Before the item's own start: what that is told in place of its kind's object and model, until it has run (Ran)
    template<class Bus>
    void Wear(Bus& bus, uint32_t now, uint32_t actor, int i, uint8_t kind) {
        const auto shape = ShapeOf(bus, i, kind);
        if (!shape.Object) return;
        bool loaded = false;
        const int slot = SlotOf(bus, now, shape.Object, &loaded);
        if (slot < 0 || !loaded) {
            if (Tracing()) std::fprintf(stderr, "TRIAEVUM_VR randomizer test: check %d keeps its look (object %X is not loaded)\n", i, shape.Object);
            return;
        }
        shaped = actor, shapedDraw = shape.Draw, shapedSlot = uint8_t(slot), shapedModel = shape.Model;
        if (Tracing()) std::fprintf(stderr, "TRIAEVUM_VR randomizer test: check %d is shown by object %X (slot %d), model %u (draw %u)\n", i, shape.Object, slot, shape.Model, shape.Draw);
    }
    // After its start: the size and the height of a held-up model, which is not a heart piece's
    template<class Bus>
    void Fit(Bus& bus, uint32_t actor) {
        uint32_t model = 0, update = 0;
        if (!bus.Read32(actor + 0x13c, &update) || update != ItemUpdate || !bus.Read32(actor + 0x210, &model) || !model) {
            if (Tracing()) std::fprintf(stderr, "TRIAEVUM_VR randomizer test: the item at %08X started without its model\n", unsigned(actor));
            return;
        }
        shapes[actor] = shapedDraw;
        if (shapedDraw >= 109 && shapedDraw <= 114) tints[actor] = shapedDraw;
    }
    // The game has just given the item's model the actor's place and size: a held-up model is drawn at its own
    template<class Bus>
    void Sizes(Bus& bus, uint32_t actor) {
        uint32_t model = 0, update = 0, word = 0;
        if (!bus.Read32(actor + 0x13c, &update) || update != ItemUpdate || !bus.Read32(actor + 0x210, &model) || !model) return;
        for (unsigned row = 0; row < 3; ++row)
            for (unsigned column = 0; column < 3; ++column)
                if (const uint32_t at = model + 0x7cU + 16U * row + 4U * column; bus.Read32(at, &word))
                    (void)bus.Write32(at, std::bit_cast<uint32_t>(std::bit_cast<float>(word) * ShapeGrowth));
    }
    // Rupees of every kind share one model. The game shows one of them by this call.
    template<class Process>
    bool Tint(Process& process) {
        auto& bus = process.Memory();
        const auto at = tints.begin();
        const uint32_t actor = at->first, draw = at->second;
        tints.erase(at);
        uint16_t id = 0;
        uint32_t update = 0, model = 0;
        if (!bus.Read16(actor, &id) || id != LooseItem || !bus.Read32(actor + 0x13c, &update) || update != ItemUpdate ||
            !bus.Read32(actor + 0x210, &model) || !model) return false;
        const std::array<uint32_t, 2> args{model, draw - 1U};
        std::string error;
        (void)process.InvokeFunction(0x00369178U, args, 0x60000000U, &error);
        return true;
    }
    // For tests: how far a purchase has come
    template<class Bus>
    void TraceSale(Bus& bus, uint32_t actor) const {
        static std::array<uint32_t, 10> last{};
        std::array<uint32_t, 10> now{};
        uint8_t step = 0, talk = 0;
        uint32_t moved = 0, pad = 0;
        uint16_t state = 0, rupees = 0;
        uint8_t shelf = 0, pending = 0, mode = 0;
        uint32_t player = 0, scene = 0;
        (void)bus.Read16(actor + 0x2a0, &state), (void)bus.Read8(actor + 0x2fa, &shelf), (void)bus.Read16(Save + 0x48, &rupees);
        if (bus.Read32(0x005043e0U, &scene) && scene && bus.Read32(scene + 0x20acU, &player) && player)
            (void)bus.Read8(player + PendingItem, &pending), (void)bus.Read8(scene + 0x2a90U, &mode),
            (void)bus.Read32(scene + 0x18U, &pad), (void)bus.Read32(player + 0x1710U, &now[5]), (void)bus.Read32(player + 0x1714U, &now[6]);
        now[0] = state, now[1] = shelf, now[2] = rupees, now[3] = pending, now[4] = mode;
        (void)bus.Read8(0x005c1878U + 0xf38U, &step), (void)bus.Read32(actor + 0x378, &moved), (void)bus.Read8(0x005c1878U + 0xfa4U, &talk);
        now[7] = step, now[8] = moved == 0x3f800000U, now[9] = pad & 0xffffU;
        if (now == last) return;
        last = now;
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: text step %u (%u), near %.2f, pressed %04x; keeper step %u, shelf %u, %u rupees, offered %02x, message %02x, flags %08x %08x\n",
                     now[7], talk, double(std::bit_cast<float>(moved)), now[9], now[0], now[1], now[2], now[3], now[4], now[5], now[6]);
    }
    // While an actor starts it finds this flag of the room as it is told here.
    template<class Bus>
    void Pretend(Bus& bus, uint32_t actor, uint32_t flags, unsigned flag, bool set) {
        if (borrowing == borrowers.size()) return;
        borrowers[borrowing++] = {actor};
        Lend(bus, flags + (flag < 32 ? 0 : 4), 1U << (flag & 31), set ? ~0U : 0U);
    }
    template<class Bus>
    void Starts(Bus& bus, uint32_t actor, uint16_t id) {
        if (!things.empty()) things.erase(actor);
        if (!carriers.empty()) carriers.erase(actor);
        if (!tints.empty()) tints.erase(actor);
        if (!shapes.empty()) shapes.erase(actor);
        if (shaped == actor) shaped = 0;
        if (id == LockedDoor && Playing(bus)) return KeepDoors(bus);
        if (id == ChestActor && Playing(bus) && !looks.empty()) {
            uint32_t now;
            uint16_t scene, params;
            if (bus.Read32(0x005043e0U, &now) && now && bus.Read16(now + 0x104, &scene) && scene != 16 && bus.Read16(actor + 0x1c, &params))
                if (const int i = IndexOf(Identify(master, scene, ChestActor, params & 31, -1)); i >= 0) Timesavers::Dress(bus, actor, looks[unsigned(i)]);
        }
        // What the Lens of Truth would show is not what lies there.
        if (uint32_t at; id == ChestPreview && Playing(bus) && InChestGame(bus, at) && game->Rules[Settings::GameKeys] > 1) preview = actor;
        if (id == 0x195 && Playing(bus)) {          // A scrub who has sold his goods has left.
            uint16_t which;
            if (const int i = bus.Read16(actor + 0x1c, &which) ? IndexOf(Scrub(bus, which)) : -1; i >= 0 && borrowing < borrowers.size()) {
                borrowers[borrowing++] = {actor};
                if (Found(bus, i)) (void)bus.Write16(actor + 0x1c, 2);
                Lend(bus, Save + 0xf08U, 0x800U, Found(bus, i) ? ~0U : 0U);
                Lend(bus, Save + 0xf40U, 0xc0000U, 0U);
            }
            return;
        }
        uint32_t now;
        uint16_t params;
        if (!IsThing(id) || !Playing(bus) || !bus.Read32(0x005043e0U, &now) || !now || !bus.Read16(actor + 0x1c, &params)) return;
        const uint32_t switches = now + 0x2228U, collected = now + 0x2244U;
        if (id == LooseItem) {
            chus.erase(actor);
            if (std::exchange(chuNext, false)) chus.insert(actor);
        }
        if (id == LooseItem && busy) {
            int i = falls;
            falls = -1;
            uint16_t gone;
            if (auto& from = things[busy]; from.Id == RupeeTower && bus.Read16(busy + 0x1c4, &gone)) {
                // It puts out those again which are still there.
                unsigned part = 0;
                for (unsigned left = ++from.Rupees; part < 7 && left; ++part) left -= !((gone >> part) & 1U);
                i = IndexOf(Rooms::ThingAt(master, from.Spot, part));
            }
            if (i >= 0 && !Found(bus, i)) Dress(bus, now, actor, i);
            return;
        }
        // A heart piece or a key which lies there by itself, with a check of its own: there until that is found
        if (const uint8_t kind = params & 0xff, flag = (params >> 8) & 0x3f; id == LooseItem && flag && (kind == HeartPieceLook || kind == KeyLook)) {
            uint16_t scene = 0;
            if (bus.Read16(now + 0x104, &scene) && scene <= 0xff)
                if (const int i = IndexOf(FreestandingSource, uint8_t(scene), flag); i >= 0 && !Found(bus, i)) {
                    Wear(bus, now, actor, i, kind);
                    return Pretend(bus, actor, collected, flag, false);
                }
        }
        Held held;
        held.Id = id, held.Spot = rooms.Find(bus, now, actor);
        if (!held.Spot.Known()) {
            if (Tracing()) std::fprintf(stderr, "TRIAEVUM_VR randomizer test: thing %x (%x) is in no list\n", id, params);
            return;
        }
        held.Index = IndexOf(Rooms::ThingAt(master, held.Spot));
        const bool waits = held.Index >= 0 && !Found(bus, held.Index);
        if (Tracing())
            std::fprintf(stderr, "TRIAEVUM_VR randomizer test: thing %x (%x) is %u of room %u, setup %u: %s\n", id, params, held.Spot.Index, held.Spot.Room,
                         held.Spot.Setup, held.Index < 0 ? "no check" : waits ? "waits" : "found");
        switch (id) {
        case LooseItem:
            if (!waits) return;
            Dress(bus, now, actor, held.Index);
            if (const unsigned flag = (params >> 8) & 0x3f) Pretend(bus, actor, collected, flag, false);
            return;
        case RoundPot: case SmallCrate: case Beehive:
            if (!waits) return;
            (void)bus.Write16(actor + 0x1c, uint16_t((params & (id == Beehive ? ~0x3f1fU : ~0x1fU)) | HeartPieceLook));
            break;
        case BigCrate:
            if (!waits) return;
            (void)bus.Write16(actor + 0x14, HeartPieceLook);
            break;
        case FlyingPot:
            if (!waits) return;
            (void)bus.Write16(actor + 0x1c, uint16_t((params & 0x3fU) | HeartPieceLook << 6));
            break;
        case WonderItem:
            if (!waits) return;
            // Its own number for a heart piece
            (void)bus.Write16(actor + 0x1c, uint16_t((params & ~(0x1fU << 6)) | 1U << 6));
            if ((params & 0x3f) != 0x3f) Pretend(bus, actor, switches, params & 0x3f, false);
            break;
        case RupeeTower: {
            bool any = false, left = false;
            for (unsigned part = 1; part < 8; ++part)
                if (const int i = IndexOf(Rooms::ThingAt(master, held.Spot, part)); i >= 0) any = true, left = left || !Found(bus, i);
            if (!any) return;
            if (left) Pretend(bus, actor, switches, params & 0x3f, false);
            break;
        }
        case SpinningPot: case SkullPot: break;
        case SilverRupee:
            if (game->Rules[Settings::SilverRupees] == Settings::SilverInPlace) return;
            if (const unsigned type = params >> 12; type == 1) {
                // It is there until it is found, whether or not its door is open.
                if (held.Index < 0) return;
                Pretend(bus, actor, switches, params & 0x3f, !waits);
                if (!waits) return;
            } else if (type == 0) {
                const int i = IndexOf(rooms.Puzzle(master, held.Spot, params));
                if (i < 0) return;
                const auto& map = master ? Logic::MqMap : Logic::NormalMap;
                held.Puzzle = Logic::PuzzleOf(map.Places[Logic::PlaceCoded(map, game->Placed.Entries[unsigned(i)].Place)].Holds);
            } else return;
            break;
        default: return;
        }
        things[actor] = held;
    }
    // ---- Bombchus ----

    // With the first ones Link has their bag, and then they are left behind as bombs are.
    std::set<uint32_t> chus;
    bool chuNext = false;
    uint32_t coin = 1;
    template<class Bus>
    bool Bag(Bus& bus, unsigned slot) const {
        uint8_t item;
        return bus.Read8(Save + 0x8c + slot, &item) && item != 0xff;
    }
    bool FreeChus() const { return game->Rules[Settings::FreeBombchus] != 0; }
    static constexpr bool IsChus(uint32_t id) { return id == 0x03 || id == 0x6a || id == 0x6b; }

    // ---- The fishing pond ----

    static constexpr uint16_t Angler = 0xfe;
    static constexpr uint32_t Pond = 0x0053142cU;
    bool lured = false;
    // Easier: the loach is always there, the sinking lure lies at the place nearest to Link, and it wins the prizes as well.
    template<class Bus>
    void Pool(Bus& bus, uint32_t actor) {
        uint16_t params = 0, stage = 0, talk = 0;
        uint8_t lies = 0, lure = 0;
        if (game->Rules[Settings::Loach] != 2 || !bus.Read16(actor + 0x1c, &params)) return;
        // Every fourth game has the loach, every eighth another sky.
        Lend(bus, Save + 0xed8U, 0x70000U, 0x30000U);
        uint32_t link = 0;
        if (params != 1 || !play || !bus.Read32(play + 0x20ac, &link) || !link || !bus.Read16(Pond + 0x30, &stage) ||
            !bus.Read8(Pond + 1, &lies) || !bus.Read8(Pond + 0x12, &lure) || !bus.Read16(actor + 0x1b4, &talk)) return;
        if (lure == 2 && (talk == 10 || talk == 11)) Lend(bus, Pond + 0x10, 0x00ff0000U, 0U);
        if (stage != 2) lured = false;
        else if (lies || !std::exchange(lured, true)) {
            float nearest = 1e12f;
            for (uint8_t i = 0; i < 4; ++i) {
                float away = 0;
                for (uint32_t axis = 0; axis < 3; ++axis) {
                    uint32_t bits = 0;
                    uint16_t place = 0;
                    (void)bus.Read32(link + 0x28 + 4 * axis, &bits);
                    (void)bus.Read16(0x00531570U + 6U * i + 2U * axis, &place);
                    const float d = std::bit_cast<float>(bits) - float(int16_t(place));
                    away += d * d;
                }
                if (away < nearest) nearest = away, lies = uint8_t(i + 1);
            }
            (void)bus.Write8(Pond + 1, lies);
        }
    }

    // ---- The chest game ----

    // Its doors lock again whenever Link leaves, its keys are taken and its chests shut.
    // With its keys in the pool all of that is kept.
    static constexpr uint32_t GameDoors = Gates::SceneFlags(95, Gates::SpareFlags), GameKeysWord = Save + 0xe4U;
    static constexpr uint16_t ChestSeller = 0x17c, ChestRoom = 0x155, ChestPreview = 0x10f, LockedDoor = 0x2e;
    uint32_t preview = 0;
    bool ChestGame() const { return game->Rules[Settings::GameKeys] != 1; }
    template<class Bus>
    bool InChestGame(Bus& bus, uint32_t& now) const {
        uint16_t scene;
        return ChestGame() && bus.Read32(0x005043e0U, &now) && now && bus.Read16(now + 0x104U, &scene) && scene == 16;
    }
    template<class Bus>
    void KeepDoors(Bus& bus) const {
        uint32_t now, flags, kept;
        if (!InChestGame(bus, now) || !bus.Read32(now + 0x222cU, &flags) || !bus.Read32(GameDoors, &kept)) return;
        const uint32_t open = game->Rules[Settings::GameKeys] ? (flags | kept) & 0x3fU : 0x3fU;
        if ((flags & 0x3fU) != open) (void)bus.Write32(now + 0x222cU, flags | open);
        if (kept != open) (void)bus.Write32(GameDoors, open);
    }
    template<class Bus>
    void ChestRooms(Bus& bus, uint16_t id, uint32_t actor, bool starts) {
        uint32_t now, word;
        if (!InChestGame(bus, now) || game->Rules[Settings::GameKeys] < 2) return;
        const uint32_t chests = now + 0x2238U;
        const auto hold = [&](uint32_t at, uint32_t mask) { if (bus.Read32(at, &word)) Lend(bus, at, mask, word); };
        if (id == ChestSeller && starts) hold(chests, ~0U), hold(GameKeysWord, 0xffU);
        // Each room shuts both its chests once one is open, or opens the other.
        if (id == ChestRoom && starts) Lend(bus, chests, ~0U, 0);
        if (id == ChestRoom && !starts)
            for (uint32_t which : {0x1a8U, 0x1acU})
                if (uint32_t chest; bus.Read32(actor + which, &chest) && chest) Lend(bus, chest + 0x38cU, 0xffffU, 0);
        if (id == ChestActor && starts)
            for (unsigned i = 0; i + 1 < borrowing; ++i)
                for (unsigned k = 0; k < borrowers[i].Count; ++k)
                    if (const auto& loan = borrowers[i].Loans[k]; loan.At == chests) return Lend(bus, chests, ~0U, loan.Old);
    }

    template<class Bus>
    void Works(Bus& bus, uint32_t actor, Held& held) {
        busy = actor, falls = -1, held.Bombs = held.Rupees = 0;
        // One item, however many it had
        if (held.Id == WonderItem) (void)bus.Write16(actor + 0x1b2, 0);
        if (held.Puzzle < 0 || borrowing == borrowers.size()) return;
        uint16_t needs;
        if (!bus.Read16(actor + 0x1aa, &needs)) return;
        borrowers[borrowing++] = {actor};
        Lend(bus, SilverCount, 0xffffU, Silvers(bus, unsigned(held.Puzzle)) >= needs ? needs : 0U);
    }
    template<class Bus>
    void Worked(Bus& bus, uint32_t actor) {
        busy = 0, falls = -1;
        const auto at = things.find(actor);
        uint32_t step;
        if (at == things.end() || at->second.Id != SilverRupee || at->second.Puzzle >= 0 || !bus.Read32(actor + 0x1a4, &step) ||
            step != SilverTaken) return;
        gifts.push_back(at->second.Index);
        things.erase(at);
    }
    // What is only counted is Link's at once.
    static constexpr bool Small(const Award& award) {
        return (award.Do == Effect::Row && (Look(award) != HeartPieceLook || award.Id == 0x02 || award.Id == 0x07)) || award.Do == Effect::Health;
    }
    template<class Process>
    bool Gift(Process& process) {
        auto& bus = process.Memory();
        const int i = gifts.front();
        const auto award = Found(bus, i) ? Award{} : AwardAt(bus, i);
        if (!award.Valid()) return gifts.erase(gifts.begin()), false;
        if (!Small(award)) return quiet >= 8 && Give(process, i, award);
        gifts.erase(gifts.begin());
        Log("given", i, award);
        Keep(bus, i);
        if (const auto item = Apply(bus, award); item != 0xff) owed.push_back(item);
        return false;
    }
    // From nobody, where Link stands
    template<class Process>
    bool Give(Process& process, int i, const Award& award) {
        auto& bus = process.Memory();
        uint32_t now, player, place;
        if (!bus.Read32(0x005043e0U, &now) || !now || !bus.Read32(now + 0x20acU, &player) || !player) return false;
        for (unsigned at = 0; at < 0x200; at += 4) (void)bus.Write32(Giver + at, 0);
        for (unsigned at = 0x28; at < 0x34; at += 4) if (bus.Read32(player + at, &place)) (void)bus.Write32(Giver + at, place);
        (void)bus.Write16(Giver, 1);
        (void)bus.Write32(Giver + 0x13c, 0x001311ccU);      // Player forgets an actor without an update.
        quiet = 0;
        Hand(process, now, Giver, i, award);
        if (Tracing()) {
            uint32_t who = 0;
            uint8_t what = 0;
            (void)bus.Read32(player + PendingActor, &who), (void)bus.Read8(player + PendingItem, &what);
            std::fprintf(stderr, "TRIAEVUM_VR randomizer: offered to Link, who now looks at %08X, %02X\n", unsigned(who), unsigned(what));
        }
        return true;
    }

    // ---- Goals ----

    // Ganon's Boss Key once Link has enough of what it asks for. A hunt's last piece
    // brings it without a word, and the story's end. True if the game was called.
    template<class Process>
    bool Goal(Process& process) {
        auto& bus = process.Memory();
        uint32_t now, pieces = 0;
        const bool hunt = goals.Key.What == Settings::Needs::Triforces;
        if (goals.Key.What <= Settings::Needs::Native || goals.Key.What >= Settings::Needs::Scene) return false;
        if (ending) return End(process);
        if (quiet < 30 || Found(bus, hunt ? HuntGoal : KeyGoal) || !bus.Read32(PiecesWord, &pieces) || !Gates::Reached(bus, goals.Key, pieces) ||
            !bus.Read32(0x005043e0U, &now) || !now) return false;
        auto award = AwardOf(Logic::Item::Boss_Key_Ganons_Castle);
        award.Item = Logic::Item::Boss_Key_Ganons_Castle;
        if (hunt) {
            quiet = 0;
            Log("reached", HuntGoal, award);
            Keep(bus, HuntGoal);
            (void)Apply(bus, award);
            ending = 1;
            const std::array<uint32_t, 2> save{now, 0};
            std::string error;
            (void)process.InvokeFunction(0x002fdac8U, save, 0x60000000U, &error);
            return true;
        }
        return Give(process, KeyGoal, award);
    }
    // The game is saved first, then the story ends as it does after Ganon's fall.
    template<class Process>
    bool End(Process& process) {
        auto& bus = process.Memory();
        uint32_t now;
        uint8_t trigger;
        if (!bus.Read32(0x005043e0U, &now) || !now || !bus.Read8(now + 0x5c2d, &trigger)) return false;
        const std::array<uint32_t, 0> none{};
        std::string error;
        if (ending > 0) {           // Its write is watched, and then its request let go.
            uint32_t written = 0;
            const bool asked = process.InvokeFunctionWithResult(0x002fdaa4U, none, 0x60000000U, &written, &error);
            if (++ending > 900 || !asked || written) ending = asked && written ? -1 : -2;
            return true;
        }
        if (ending == -1) {
            (void)process.InvokeFunction(0x002fda7cU, none, 0x60000000U, &error);
            ending = -2;
            return true;
        }
        if (trigger) return false;
        ending = 0;
        Travels.Direct();
        (void)bus.Write32(0x00588ef8U, 0xfff8U);
        (void)bus.Write16(now + 0x5c32, 0xa0);
        (void)bus.Write8(now + 0x5c76, 3);
        (void)bus.Write8(now + 0x5c2d, 20);
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: the hunt is over\n");
        return false;
    }

public:
    void Forget() {
        offers = {}, taking = {}, saying = false, said.clear(), token = -1, words.clear(), owed.clear(), frozen = false;
        quiet = 0, ending = 0, goals = {};
        tints.clear(), shapes.clear(), listed.clear(), shaped = 0;
        rooms.Forget(), things.clear(), carriers.clear(), chus.clear(), chuNext = lured = false, gifts.clear(), shelves.clear(), paints.clear(), keeper = 0, shop = -1, busy = 0, falls = -1;
        borrowers = {}, borrowing = 0, undone = {}, index.clear(), areaOf.clear(), game = nullptr, fairy = -1;
        looks.clear(), steps.Forget(), wearing.Arrive(), bonking.Forget(), mixed.Forget(), welcomed = false;
    }
    template<class Bus>
    bool Full(Bus& bus) { return Playing(bus); }

    // An actor offers Link an item.
    template<class Bus>
    void Offer(Bus& bus, uint32_t from, uint32_t where, uint32_t& offered) {
        const auto native = int32_t(offered);
        const auto id = uint32_t(native < 0 ? -native : native);
        if (!native || id > SpareRow || testing || !Playing(bus)) return;
        play = where;
        for (auto& offer : offers) if (offer.Actor == from) offer = {};
        uint16_t scene, actor, flag = 0;
        if (!bus.Read16(where + 0x104, &scene) || !bus.Read16(from, &actor) || scene > 0xff) return;
        const Location* check = nullptr;
        const auto carried = actor == ItemActor ? carriers.find(from) : carriers.end();
        if (actor == ChestActor) check = bus.Read16(from + 0x1c, &flag) ? Identify(master, scene, actor, flag & 31, native) : nullptr;
        else if (actor == ItemActor) check = bus.Read16(from + 0x1a8, &flag) ? Identify(master, scene, actor, flag, native) : nullptr;
        else if (actor == BossHeartActor) check = Identify(master, scene, actor, 0, native);
        else if (native > 0) check = Gift(bus, uint8_t(scene), actor, from, uint8_t(id));
        const int i = carried != carriers.end() ? carried->second : IndexOf(check);
        if (native == -0x71 && actor == ChestActor && scene == 16 && game->Rules[Settings::LensGame] && !ChestGame()) {
            // Link picks the wrong one of the two unless he can see through them.
            uint8_t lens = 0, magic = 0;
            (void)bus.Read8(Save + 0x8c + 13, &lens), (void)bus.Read8(Save + 0x4e, &magic);
            if (lens != 0x0f || !magic) offered = 0U - 0x72U;
            return;
        }
        if (i < 0) {
            // The bowling alley's goods need their bag.
            if ((IsChus(native) && FreeChus() && !Bag(bus, 8)) || (native == 0x01 && scene == 75 && !Bag(bus, 2))) offered = 0x55;
            // King Zora has already moved, so nobody can read Ruto's letter. Its bottle is empty.
            if (native == 0x15 && game->Rules[Settings::ZoraFountain] == Settings::FountainOpen) offered = 0x0f;
            return;
        }
        if (native > 0 && Found(bus, i)) {
            if (!Stock(uint8_t(id))) offered = BlueRupee;
            return;
        }
        const auto award = AwardAt(bus, i);
        if (!award.Valid()) return;
        const bool chest = native < 0;
        const uint8_t gives = award.Do == Effect::Row ? award.Id : chest && award.Do == Effect::Trap ? ChestTrap : SpareRow;
        offered = chest ? 0U - gives : gives;
        offers[nextOffer++ % offers.size()] = {from, i, award};
    }
    // Player looks at what he is offered. The spare entry is made out to it.
    template<class Bus>
    void Take(Bus& bus, uint32_t player, uint32_t where) {
        uint32_t actor;
        uint8_t pending;
        // An item's draw number below zero is the game's sign for a small thing: Link only kicks the chest.
        const auto turn = [&](uint8_t item, bool quick) {
            uint16_t draw;
            if (!bus.Read16(Row(item) + 2, &draw) || (int16_t(draw) <= 0) == quick) return false;
            return bus.Write16(Row(item) + 2, uint16_t(0U - draw));
        };
        if (kicked) (void)turn(uint8_t(kicked), false), kicked = 0;
        if (!player || !bus.Read32(player + PendingActor, &actor) || !actor || !bus.Read8(player + PendingItem, &pending) || !pending ||
            !Playing(bus)) return;
        play = where;
        const uint8_t id = pending & 0x80 ? uint8_t(0U - pending) : pending;
        taking = {}, saying = false;
        for (const auto& offer : offers) if (offer.Actor == actor && offer.Index >= 0) taking = offer;
        if (taking.Index < 0) return;
        const auto& award = taking.Gives;
        if (id != (award.Do == Effect::Row ? award.Id : award.Do == Effect::Trap && (pending & 0x80) ? ChestTrap : SpareRow)) {
            taking = {};
            return;
        }
        saying = true;
        const bool quick = (pending & 0x80) && game->Rules[Settings::FastChests];
        if (id != SpareRow) {
            if (quick && turn(id, true)) kicked = id;
            return;
        }
        // The small key's number can always be taken. What it stores is decided as it is shown.
        const bool plain = (award.Do == Effect::Key && award.Count == 1) || award.Do == Effect::Trap || award.Id == 0x71 || quick;
        const uint16_t model = plain ? uint16_t(0U - award.Draw) : award.Draw;
        (void)bus.Write8(Row(SpareRow), 0x77);
        (void)bus.Write8(Row(SpareRow) + 1, 0x80);
        (void)bus.Write16(Row(SpareRow) + 2, model);
        (void)bus.Write8(Row(SpareRow) + 4, award.Text);
    }
    // The check which an actor offers, or -1
    int Offering(uint32_t from) const {
        for (const auto& offer : offers) if (offer.Actor == from && from) return offer.Index;
        return -1;
    }
    // Whether Player has to stop and show this actor's item, also one which he has
    bool Present(uint32_t from) const { return taking.Index >= 0 && taking.Actor == from && !(Small(taking.Gives) && carriers.contains(from)); }

    // How many of a puzzle's silver rupees Link has
    template<class Bus>
    unsigned Silvers(Bus& bus, unsigned puzzle) const {
        uint32_t word = 0;
        if (game && game->Rules[Settings::SilverRupees] == Settings::SilverRemoved) return 15;
        return bus.Read32(SilverWord(puzzle), &word) ? (word >> (puzzle % 8 * 4)) & 15U : 0U;
    }
    // Whether a loose item stores itself, in EnItem00_Update. It keeps its own pointer elsewhere.
    static constexpr bool FromItem(uint32_t back) { return back >= 0x0022b71cU && back < 0x0022bc80U; }
    // The room's list of actors, as it is in the game's file
    template<class Bus>
    void Listed(Bus& bus, uint16_t scene, uint32_t rows, unsigned count) {
        if (Playing(bus)) rooms.Listed(bus, scene, rows, count);
    }
    // Bombs or Bombchus, whichever Link is short of. False, and the bombs stay as they are.
    template<class Bus>
    bool Picks(Bus& bus, uint32_t kind) {
        uint8_t bombs = 0, bombchus = 0;
        if ((kind != 4 && kind != 0x0b && kind != 0x19) || !Playing(bus) || !FreeChus() || !Bag(bus, 8) ||
            !bus.Read8(Save + 0xa6 + 2, &bombs) || !bus.Read8(Save + 0xa6 + 8, &bombchus)) return true;
        const bool few = bombchus < 15, short_ = bombs < 15;
        coin = coin * 1103515245U + 12345U;
        chuNext = !Bag(bus, 2) || (few != short_ ? few : ((coin >> 16) & 1U) != 0);
        return !chuNext;
    }
    // An actor leaves an item behind.
    template<class Bus>
    void Drops(Bus& bus, uint32_t& params) {
        if (!busy) return;
        auto& held = things[busy];
        int i = held.Index;
        if (held.Id == SpinningPot) {
            const unsigned type = params & 0xff,
                           part = type == 4 ? 1 + held.Bombs++ : type == 0 ? 4 + held.Rupees++ : type == 2 ? 7 : type == 1 ? 8 : 0;
            i = part ? IndexOf(Rooms::ThingAt(master, held.Spot, part)) : -1;
        } else if (held.Id == SkullPot) {
            // The last of three leaves nine rupees.
            i = (params & 0xff) < 3 ? IndexOf(Rooms::ThingAt(master, held.Spot, 1 + held.Rupees++)) : -1;
        } else held.Index = -1;
        if (i < 0 || Found(bus, i)) return;
        falls = i;
        params = (params & 0x8000U) | HeartPieceLook;
    }

    // The game stores an item. False if it shall not, else with the item to store.
    template<class Bus>
    bool Store(Bus& bus, uint32_t back, uint32_t where, uint32_t actor, uint32_t& item) {
        if (item > 0xff || !Playing(bus)) return true;
        play = where;
        if (FromItem(back)) {
            const auto carried = carriers.find(actor);
            uint8_t five;
            if (carried == carriers.end() && chus.contains(actor) && bus.Read8(0x53b99cU + 6U * (0x6aU - 1U), &five)) item = five;
            if (carried == carriers.end() || Found(bus, carried->second)) return true;
            Log("picked up", carried->second, AwardAt(bus, carried->second));
            Keep(bus, carried->second);
            return true;
        }
        if (item == SoldOut) {
            uint8_t mask;
            if (bus.Read8(Save + 0x8c + Trades[0].Slot, &mask)) Part(bus, mask);
            return true;
        }
        int i = -1;
        Award award;
        if (back == Shown) {
            if (taking.Index < 0 || taking.Done) return true;
            i = taking.Index, award = taking.Gives;
            taking.Done = true;
        } else {
            i = Scene(bus, back, actor, uint8_t(item));
            if (i < 0) return true;
            if (Found(bus, i)) return false;
            award = AwardAt(bus, i);
            if (!award.Valid()) return true;
        }
        Log(back == Shown ? "taken" : "given", i, award);
        said[i] = award;
        Keep(bus, i);
        if (back == Shown) Swapped(bus, i);
        const auto stored = Apply(bus, award);
        item = stored;
        return stored != 0xff;
    }
    // What was handed over for it
    template<class Bus>
    void Swapped(Bus& bus, int i) const {
        if (i >= HuntGoal) return;
        const auto& map = master ? Logic::MqMap : Logic::NormalMap;
        const auto place = Logic::PlaceCoded(map, game->Placed.Entries[unsigned(i)].Place);
        if (place >= Logic::MaxPlaces) return;
        for (const auto& check : Locations) {
            if (check.Id() != map.Places[place].Check) continue;
            if (check.Kind == GiftSource && check.Flag == 0x0e) Part(bus, 0x2e);
            if (check.Kind == GiftSource && check.Flag >= 0x1f && check.Flag <= 0x26) Part(bus, uint8_t(check.Flag + 0x10));
            return;
        }
    }
    // Nobody is in a hurry when a trade item can lie anywhere.
    template<class Bus>
    bool Hurry(Bus& bus, uint32_t back) {
        return (back != 0x00104bc4U && back != 0x00112444U && back != 0x00134d80U) || !Playing(bus) || !Keeps();
    }
    // On loading, the game takes Zelda's letter back from a Link who has not yet
    // learnt her song, and an item which would have spoiled meanwhile.
    template<class Bus>
    void LoadUndo(Bus& bus, uint32_t pc) {
        uint32_t now;
        while (undone.Count) {
            const auto& loan = undone.Loans[--undone.Count];
            if (bus.Read32(loan.At, &now)) (void)bus.Write32(loan.At, (now & ~loan.Mask) | loan.Old);
        }
        if ((pc != LoadUndoes[0] && pc != LoadUndoes[2]) || !Playing(bus)) return;
        if (pc == LoadUndoes[2] && !Keeps()) return;
        if (pc == LoadUndoes[0]) std::fprintf(stderr, "TRIAEVUM_VR randomizer: trade items kept as they were saved\n");
        const uint32_t at = pc == LoadUndoes[0] ? Gates::QuestItems : (Save + 0x8c + Trades[1].Slot) & ~3U;
        const uint32_t mask = pc == LoadUndoes[0] ? 1U << 12 : 0xffU << (8U * ((Save + 0x8c + Trades[1].Slot) & 3U));
        if (!bus.Read32(at, &now) || !bus.Write32(at, now | mask)) return;
        undone.Loans[undone.Count++] = {at, mask, now & mask};
    }

    // A message is about to load. Those which name a scene's gift name the new one.
    // The notes of the Ocarina which Link can play, as bits of Logic::NoteItems. He can
    // play them all while someone teaches him a song.
    template<class Bus>
    uint8_t Notes(Bus& bus) {
        uint32_t has = 0, now = 0;
        uint8_t mode = 0;
        if (!Playing(bus) || !game->Rules[Settings::Notes] || !bus.Read32(NotesWord, &has)) return 0x1f;
        if (bus.Read32(0x005043e0U, &now) && now && bus.Read8(now + 0x2a90U, &mode) && mode >= 0x12 && mode <= 0x1a) return 0x1f;
        return uint8_t(has & 0x1f);
    }
    // Shops
    // The goods which this room's shop needs are loaded in place of those it had.
    template<class Bus>
    void Objects(Bus& bus, uint32_t room, uint32_t now, uint32_t command) {
        if (!Playing(bus)) return;
        int which = -1;
        uint16_t type = 0;
        for (unsigned step = 1; step < 24; ++step) {
            uint8_t code = 0, count = 0;
            uint32_t rows = 0;
            if (!bus.Read8(command + 8 * step, &code) || code == 0x14) break;
            if (code != 1 || !bus.Read8(command + 8 * step + 1, &count) || !bus.Read32(command + 8 * step + 4, &rows)) continue;
            for (unsigned i = 0; i < count; ++i) {
                uint16_t id = 0;
                if (bus.Read16(room + rows + 16 * i, &id) && id == KeeperActor && bus.Read16(room + rows + 16 * i + 14, &type)) which = ShopOf(type);
            }
            break;
        }
        uint8_t count = 0, scenes = 0;
        uint32_t offset = 0;
        if (which < 0 || !bus.Read8(command + 1, &count) || !bus.Read32(command + 4, &offset) || !bus.Read8(now + 0x3a59U, &scenes) ||
            room + offset == ShopObjects) return;
        std::vector<uint16_t> wanted, native, keeps, list;
        const auto add = [](std::vector<uint16_t>& to, uint16_t id) { if (std::find(to.begin(), to.end(), id) == to.end()) to.push_back(id); };
        uint16_t id = 0, row = 0;
        for (unsigned k = 0; k < 8; ++k) {
            const unsigned slot = unsigned(which) * 8 + k;
            if (bus.Read16(ShopLists + 64U * type + 8U * k, &row) && row < 0x32 && bus.Read16(ShopRows + ShopRowSize * row, &id)) add(native, id);
            const int ours = ShopRow(bus, slot);
            add(wanted, ours >= 0 ? ModelOf(bus, slot, ours).Object : id);
            if (prices[slot] >= 0) add(wanted, SoldObject);
        }
        for (unsigned k = 0; k < 3; ++k) if (bus.Read16(KeeperObjects + 6U * type + 2U * k, &id)) add(keeps, id);
        for (unsigned i = 0; i < count; ++i) {
            if (!bus.Read16(room + offset + 2 * i, &id)) return;
            const auto in = [&](const std::vector<uint16_t>& of) { return std::find(of.begin(), of.end(), id) != of.end(); };
            if (!in(native) || in(wanted) || in(keeps)) add(list, id);
        }
        for (auto object : wanted) add(list, object);
        if (list.size() + scenes > 19U) list.resize(19U - scenes);
        for (unsigned i = 0; i < list.size(); ++i) (void)bus.Write16(ShopObjects + 2 * i, list[i]);
        (void)bus.Write8(command + 1, uint8_t(list.size()));
        (void)bus.Write32(command + 4, ShopObjects - room);
    }
    // Loose items
    // The models which this room's checks show as they lie about are loaded with the room's own objects: those of
    // the scene's own heart pieces and keys, then of what the room's pots, crates and the like leave behind.
    template<class Bus>
    void Models(Bus& bus, uint32_t room, uint32_t now, uint32_t command) {
        if (!Playing(bus)) return;
        uint16_t scene = 0, id = 0;
        uint8_t count = 0, scenes = 0, number = 0xff;
        uint32_t offset = 0;
        if (!bus.Read16(now + 0x104, &scene) || scene > 0xff || !bus.Read8(command + 1, &count) || !bus.Read32(command + 4, &offset) ||
            !bus.Read8(now + 0x3a59U, &scenes) || !bus.Read8(now + 0x4c30U, &number) || room + offset == ShopObjects) return;
        // A room's file which is still as it was left has its own list again first
        if (room + offset == ModelObjects) {
            const auto was = listed.find(command);
            if (was == listed.end()) return;
            offset = was->second.first, count = was->second.second;
            (void)bus.Write8(command + 1, count), (void)bus.Write32(command + 4, offset);
        }
        std::vector<uint16_t> list, wanted;
        for (unsigned i = 0; i < count; ++i) {
            if (!bus.Read16(room + offset + 2 * i, &id)) return;
            list.push_back(id);
        }
        const auto want = [&](int i, uint8_t kind) {
            if (i < 0 || Found(bus, i)) return;
            const auto shape = ShapeOf(bus, i, kind);
            const auto in = [&](const std::vector<uint16_t>& of) { return std::find(of.begin(), of.end(), shape.Object) != of.end(); };
            if (shape.Object && !in(list) && !in(wanted)) wanted.push_back(shape.Object);
        };
        for (const auto& check : Locations)
            if (check.Kind == FreestandingSource && check.Scene == scene && (check.Bank == Both || (check.Bank == MasterQuest) == master))
                want(IndexOf(&check), HeartPieceLook);
        if (const int setup = Rooms::SetupNow(bus, uint8_t(scene), number); setup >= 0)
            for (const auto& thing : Things) {
                if (thing.Scene != scene || thing.Room != number || thing.Setup != setup || thing.Kind == SilverSource ||
                    (thing.Bank != Both && (thing.Bank == MasterQuest) != master)) continue;
                const int i = IndexOf(&thing);
                if (i >= 0 && !Found(bus, i) && Look(AwardAt(bus, i)) == HeartPieceLook) want(i, HeartPieceLook);
            }
        if (wanted.size() > ModelsMost) wanted.resize(ModelsMost);
        if (list.size() + scenes >= 19U) wanted.clear();
        else if (list.size() + wanted.size() + scenes > 19U) wanted.resize(19U - scenes - list.size());
        if (wanted.empty()) return;
        listed[command] = {offset, count};
        list.insert(list.end(), wanted.begin(), wanted.end());
        for (unsigned i = 0; i < list.size(); ++i) (void)bus.Write16(ModelObjects + 2 * i, list[i]);
        (void)bus.Write8(command + 1, uint8_t(list.size()));
        (void)bus.Write32(command + 4, ModelObjects - room);
        if (Tracing()) {
            std::fprintf(stderr, "TRIAEVUM_VR randomizer test: room %u of scene %u loads %u objects more for what lies about:", number, scene, unsigned(wanted.size()));
            for (auto object : wanted) std::fprintf(stderr, " %X", object);
            std::fprintf(stderr, "\n");
        }
    }
    // Whether Link can buy it, as the game's own answers: 0 yes, 2 not now, 4 too few Rupees.
    // False leaves it to the game.
    template<class Bus>
    bool Buys(Bus& bus, uint32_t at, uint32_t item, uint32_t& answer) {
        if (!Playing(bus)) return false;
        const auto held = shelves.find(item);
        uint16_t row = 0, rupees = 0;
        uint8_t has = 0;
        if (held == shelves.end() || !bus.Read16(item + 0x1c, &row) || !bus.Read16(Save + 0x48, &rupees)) return false;
        if (at == BuysChus) {
            if (row != ChuRow || !bus.Read8(Save + 0xa6 + 8, &has)) return false;
            const int price = Logic::WareOf(goods[held->second])->Price;
            return answer = (Bag(bus, 8) ? has >= 50 : FreeChus()) ? 2 : int16_t(rupees) >= price ? 0 : 4, true;
        }
        if (prices[held->second] < 0 || row != DealRow) return false;
        return answer = int16_t(rupees) >= prices[held->second] ? 0 : 4, true;
    }
    // Whether a thing on a shelf has become another one. A deal is sold out once it is sold.
    template<class Bus>
    bool Changes(Bus& bus, uint32_t item) {
        uint16_t row = 0;
        const auto held = shelves.find(item);
        if (held == shelves.end() || !Playing(bus) || !bus.Read16(item + 0x1c, &row) || row != DealRow ||
            !Found(bus, IndexOf(ShopCheck(held->second)))) return false;
        return bus.Write16(item + 0x1c, SoldRow);
    }
    const std::string& Words() const { return words; }
    template<class Bus>
    void Load(Bus& bus, uint32_t& text) {
        Speak(bus, text);
        source = 0, spoken = text;
        const unsigned how = Playing(bus) ? game->Rules[Settings::Texts] : Settings::TextsPlain;
        if (!how || (how != Settings::TextsAll && !words.empty())) return;
        source = mixed.Of(bus, text, seed, how);
        if (source) words = how == Settings::TextsAll ? Hinted(bus, source) : std::string();
        if (!words.empty()) source = 0;
    }
    template<class Bus>
    void Speak(Bus& bus, uint32_t& text) {
        words.clear();
        if (!Playing(bus)) return;
        if (saying && text == TextOf(bus, taking.Gives)) {
            uint32_t word = 0;
            (void)bus.Read32(PiecesWord, &word);
            pieces = taking.Gives.Do == Effect::Silver ? Silvers(bus, taking.Gives.Area) + (taking.Done ? 0U : taking.Gives.Count) :
                                                         word + !taking.Done;
            saying = false;
            Say(taking.Gives, uint8_t(text));
            return;
        }
        if (words = ShelfWords(bus, text); !words.empty()) return;
        words = Hinted(bus, text);
        if (Tracing()) std::fprintf(stderr, "TRIAEVUM_VR randomizer test: text %04X%s\n", text, words.empty() ? "" : " is a hint");
        if (!words.empty()) return;
        for (unsigned which = 0; which < std::size(ScrubWords); ++which) {
            if (text != ScrubWords[which]) continue;
            const auto* check = Scrub(bus, which);
            const int i = IndexOf(check);
            if (i >= 0 && !Found(bus, i)) words = ScrubOffer(ScrubPrice(*check, which));
            return;
        }
        const int i = Spoken(text);
        if (i < 0) return;
        if (!said.contains(i)) said[i] = AwardAt(bus, i);
        const auto& award = said[i];
        if (!award.Valid()) return;
        text = TextOf(bus, award);
        Say(award, uint8_t(text));
    }
    // Whether the game could make something of the last message
    static void WasRead(uint32_t result) {
        if (!result && Tracing()) std::fprintf(stderr, "TRIAEVUM_VR randomizer test: the text was refused\n");
    }
    template<class Bus>
    void ReadText(Bus& bus, uint32_t back, uint32_t& text, uint32_t& length) {
        if (back == MessageRead && words.empty() && source) return (void)mixed.Words(bus, spoken, text, length);
        if (words.empty() || back != MessageRead || words.size() >= PageSize) return;
        for (unsigned i = 0; i < words.size(); ++i) if (!bus.Write8(Page + i, uint8_t(words[i]))) return;
        text = Page, length = uint32_t(words.size());
        words.clear();
    }

    // Each frame until an actor's start runs, before the game asks whether its object is loaded: a loose item which
    // will show another thing's model waits for that thing's object as an actor waits for its own. What a pot or
    // the like leaves behind comes long after the room's objects and does not wait.
    template<class Bus>
    void Waits(Bus& bus, uint32_t actor) {
        uint16_t id = 0, params = 0;
        uint32_t start = 0, now = 0;
        uint8_t kind = 0;
        if (!actor || !bus.Read16(actor, &id) || id != LooseItem || busy || !Playing(bus) || !bus.Read32(actor + 0x134, &start) || !start ||
            !bus.Read32(0x005043e0U, &now) || !now || !bus.Read16(actor + 0x1c, &params)) return;
        const int i = Lying(bus, now, actor, params, kind);
        if (i < 0) return;
        const auto shape = ShapeOf(bus, i, kind);
        if (!shape.Object) return;
        if (const int slot = SlotOf(bus, now, shape.Object); slot >= 0) (void)bus.Write8(actor + 0x1e, uint8_t(slot));
    }
    template<class Bus>
    void Draws(Bus& bus, uint32_t actor) {
        if (!shapes.empty() && shapes.contains(actor)) Sizes(bus, actor);
    }
    // A loose item's start has looked up its kind's object, and is about to make its model
    void ShapeSlot(uint32_t actor, uint32_t& slot) const {
        if (shaped == actor && actor) slot = shapedSlot;
    }
    void ShapeModel(uint32_t actor, uint32_t& model) const {
        if (shaped == actor && actor) model = shapedModel;
    }
    template<class Bus>
    void Runs(Bus& bus, uint32_t pc, uint32_t actor) {
        // The game updates one actor at a time, so nobody is still asking by then.
        while (pc == ActorRuns[3] && borrowing) Repay(bus);
        uint16_t id;
        if (!actor || !bus.Read16(actor, &id)) return;
        if (pc != ActorRuns[3]) Starts(bus, actor, id);
        else if (!things.empty())
            if (const auto held = things.find(actor); held != things.end()) Works(bus, actor, held->second);
        if (id == Passage::TreeMouth && Playing(bus)) Passage::OpenMouth(bus, game->Rules, actor);
        if (pc == ActorRuns[3] && Timesavers::Cares(id) && Playing(bus)) Timely(bus, id, actor);
        switch (id) {
        case 0x0b: case 0x48: case 0xc1: case 0xd3: case 0xe7: case ScrubActor: case CowActor: case 0x12a: case 0x138: case 0x146: case 0x14b: case Angler: case 0x153:
        case 0x163: case 0x164: case 0x16d: case 0x1a2: case 0x1ae: case KeeperActor: break;
        case ShelfActor: return Playing(bus) ? Shelf(bus, actor, pc != ActorRuns[3]) : void();
        case ChestActor: case ChestSeller: case ChestRoom:
            if (uint32_t now; !Playing(bus) || !InChestGame(bus, now)) return;
            break;
        default: return;
        }
        if (id == KeeperActor && pc == ActorRuns[3]) {
            if (Tracing()) TraceSale(bus, actor);
            // The game never sold its two spare rows: its question for them hears no answer.
            uint16_t step = 0;
            if (bus.Read16(actor + 0x2a0, &step) && step == SpareQuestion && Playing(bus)) (void)bus.Write16(actor + 0x2a0, PlainQuestion);
        }
        if (id == KeeperActor && pc != ActorRuns[3]) {
            // The reference has the Bombchu shop open for everyone.
            uint16_t type = 0;
            if (borrowing == borrowers.size() || !Playing(bus) || !bus.Read16(actor + 0x1c, &type) || ShopOf(type) != BombchuShop) return;
            borrowers[borrowing++] = {actor};
            return Lend(bus, Save + 0xef0U, 0x20U, 0x20U);
        }
        if (borrowing == borrowers.size() || !Playing(bus)) return;
        if (!play) (void)bus.Read32(0x005043e0U, &play);
        borrowers[borrowing++] = {actor};
        if (id == 0x0b) Fairy(bus, actor);
        else if (id == ChestActor || id == ChestSeller || id == ChestRoom) ChestRooms(bus, id, actor, pc != ActorRuns[3]);
        else Persuade(bus, id, actor);
    }
    template<class Bus>
    void Timely(Bus& bus, uint16_t id, uint32_t actor) {
        Timesavers::Around in;
        if (!bus.Read32(0x005043e0U, &in.Play) || !in.Play || !bus.Read16(in.Play + 0x104, &in.Scene)) return;
        in.Fake = Page + 0xf00U;
        if (id == Timesavers::Racer) {
            const int chest = IndexOf(ChestSource, 72, 0);
            if (chest < 0) return;
            in.RaceWon = Found(bus, chest), in.RaceHeart = Found(bus, IndexOf(FreestandingSource, 72, 7));
        }
        steps.Before(bus, game->Rules, in, id, actor);
    }
    // The cuccos in the pen were counted.
    template<class Bus>
    void Cuccos(Bus& bus, uint32_t r4) {
        if (Playing(bus)) Timesavers::CountCuccos(bus, r4, Settings::CountsOf(game->Rules, seed).Cuccos);
    }
    // What becomes Link's without anyone's doing
    template<class Bus>
    void Welcome(Bus& bus, uint32_t now) {
        const auto add = [&](int i) { if (i >= 0 && !Found(bus, i) && std::find(gifts.begin(), gifts.end(), i) == gifts.end()) gifts.push_back(i); };
        if (!welcomed && quiet >= 20) {
            welcomed = true;
            if (game->Rules[Settings::RauruGift]) add(IndexOf(RewardSource, 255, 4));
        }
        // Who was good enough for the archers' second prize gets it with the first one.
        uint16_t scene, won, quiver;
        uint32_t best;
        if (game->Rules[Settings::ShortGames] && bus.Read16(now + 0x104, &scene) && scene == 93 && bus.Read16(Save + 0xf42, &won) && (won & 1) &&
            bus.Read16(Save + 0xf08, &quiver) && !(quiver & 0x8000) && bus.Read32(Save + 0xed0, &best) && best >= 1500 && best < 100000) {
            (void)bus.Write16(Save + 0xf08, uint16_t(quiver | 0x8000));
            add(IndexOf(GiftSource, 93, 48));
        }
    }
    template<class Bus>
    void Ran(Bus& bus, uint32_t actor) {
        steps.After(bus, actor);
        if (busy == actor && busy) Worked(bus, actor);
        if (keeper == actor) keeper = 0;
        if (preview == actor && actor) (void)bus.Write32(actor + 0x140, 0), preview = 0;
        if (shaped == actor && actor) shaped = 0, Fit(bus, actor);
        if (!borrowing || borrowers[borrowing - 1].Actor != actor) return;
        if (borrowers[borrowing - 1].Fairy) FairyGave(bus, actor);
        Repay(bus);
        if (fairy < 0) return;
        const auto award = AwardAt(bus, fairy);
        if (award.Valid()) {
            Log("given", fairy, award);
            said[fairy] = award;
            Keep(bus, fairy);
            const auto item = Apply(bus, award);
            if (item != 0xff) owed.push_back(item);
        }
        fairy = -1;
    }

    // Between two frames: what is still owed, one call into the game at a time
    template<class Process>
    void Update(Process& process) {
        auto& bus = process.Memory();
        static const char* test = std::getenv("TRIAEVUM_VR_TEST_GRANT");
        if (!Playing(bus)) {
            if (melodies.Active()) melodies.Stop(bus), retune = true;
            return;
        }
        if (retune && melodies.Start(bus, tunes)) retune = false;
        Trading(bus);
        KeepDoors(bus);
        // What the third wallet holds. The game's table has the second one's amount here.
        if (uint16_t holds = 0; bus.Read16(Holdings + 6U, &holds) && holds == 500) (void)bus.Write16(Holdings + 6U, 999);
        uint32_t now, player, flags = ~0U;
        if (bus.Read32(0x005043e0U, &now) && now && bus.Read32(now + 0x20acU, &player) && player) (void)bus.Read32(player + 0x1710U, &flags);
        quiet = flags & 0x203c7c80U ? 0 : quiet + 1;
        if (now && player) Welcome(bus, now), wearing.Update(bus, game->Rules, seed, player), bonking.Update(bus, game->Rules, player);
        if (test && Try(process, test)) return;
        static const char* say = std::getenv("TRIAEVUM_VR_TEST_SAY");
        if (say && Recite(process, say)) return;
        if (owed.empty() && !gifts.empty() && Gift(process)) return;
        if (!paints.empty() && Paint(process)) return;
        if (!tints.empty() && Tint(process)) return;
        if (owed.empty() && !frozen) return (void)Goal(process);
        if (!bus.Read32(0x005043e0U, &now) || !now || !bus.Read32(now + 0x20acU, &player) || !player) return;
        std::string error;
        if (!owed.empty()) {
            const std::array<uint32_t, 2> args{now, owed.front()};
            (void)process.InvokeFunction(StoreItem, args, 0x60000000U, &error);
            owed.erase(owed.begin());
            return;
        }
        // An ice trap waits until Link has put his hands down
        if (!bus.Read32(player + 0x1710U, &flags) || (flags & 0x203c7c80U)) return;
        auto state = process.PrimaryThreadState();
        const uint32_t sp = (state.r[13] - 0x100U) & ~7U;
        uint32_t clock;
        uint16_t pace = 0;
        if (!bus.Read32(0x0051b2f4U, &clock) || !bus.Read16(clock + 0x110U, &pace) || !pace ||
            !bus.Write32(sp, (120U + pace) / (2U * pace))) return;
        frozen = false;
        state.r[13] = sp, state.r[0] = now, state.r[1] = player, state.r[2] = 3U, state.r[3] = 0U;
        state.vfp[0] = state.vfp[1] = 0U;
        (void)process.InvokeFunctionWithState(0x0035d304U, state, 0x60000000U, &error);
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: ice trap%s%s\n", error.empty() ? "" : ": ", error.c_str());
    }

    // The game changes the place itself as it gives, hatches or takes back.
    template<class Bus>
    void Trading(Bus& bus) {
        uint32_t owned;
        if (!bus.Read32(TradesWord, &owned)) return;
        const uint32_t before = owned;
        for (const auto& trade : Trades) {
            uint8_t now;
            if (!bus.Read8(Save + 0x8c + trade.Slot, &now)) return;
            if (TradeOf(now) == &trade) {
                if (owned & TradeBit(trade, now)) continue;
                if ((now == 0x22 || now == 0x2e) && (owned & TradeBit(trade, uint8_t(now - 1)))) owned &= ~TradeBit(trade, uint8_t(now - 1));
                owned |= TradeBit(trade, now);
            } else if (now == 0xff && (owned & TradeMask(trade)))
                Carry(bus, trade, uint8_t(trade.First + std::countr_zero((owned & TradeMask(trade)) >> trade.Shift)));
        }
        if (owned != before) (void)bus.Write32(TradesWord, owned);
    }

    // The trade items that Link owns, by their item numbers, for the child's or the
    // adult's place. None unless this game can hold several.
    template<class Bus>
    uint32_t Owned(Bus& bus, unsigned slot) {
        uint32_t owned = 0;
        if (!Playing(bus) || !bus.Read32(TradesWord, &owned)) return 0;
        for (const auto& trade : Trades) if (trade.Slot == slot) return (owned & TradeMask(trade)) >> trade.Shift;
        return 0;
    }
    // Carries the next one that he owns.
    template<class Bus>
    bool Next(Bus& bus, unsigned slot) {
        const uint32_t owned = Owned(bus, slot);
        for (const auto& trade : Trades) {
            uint8_t now;
            if (trade.Slot != slot || !owned || !bus.Read8(Save + 0x8c + slot, &now)) continue;
            const unsigned count = trade.Last - trade.First + 1U, from = TradeOf(now) == &trade ? now - trade.First : count - 1U;
            for (unsigned step = 1; step <= count; ++step) {
                const unsigned next = (from + step) % count;
                if (!(owned >> next & 1U) || trade.First + next == now) continue;
                Carry(bus, trade, uint8_t(trade.First + next));
                return true;
            }
        }
        return false;
    }

    // How much of the pool Link has, by the reference's areas
    template<class Bus>
    void Count(Bus& bus, Tracker& t) {
        if (!Playing(bus)) return;
        t.Regions.assign(std::size(Logic::AreaNames), {});
        for (unsigned i = 0; i < areaOf.size(); ++i) {
            const bool found = Found(bus, int(i));
            ++t.Regions[areaOf[i]].Total, t.Regions[areaOf[i]].Opened += found;
            ++t.Total, t.Opened += found;
        }
        Know(bus, t);
    }
    template<class Bus>
    void Know(Bus& bus, Tracker& t) {
        namespace O = Settings;
        const auto& rules = game->Rules;
        const auto add = [&](std::string name, std::string value) { t.Facts.emplace_back(std::move(name), std::move(value)); };
        const auto goal = [&](const char* name, const O::Goal& of) {
            constexpr const char* units[] = {"", "", "Stones", "Medallions", "Stones or Medallions", "Tokens", "Hearts", "Pieces", "", ""};
            if (of.What == O::Needs::Nothing) add(name, "Open");
            else if (*units[unsigned(of.What)]) add(name, std::to_string(of.Count) + " " + units[unsigned(of.What)]);
        };
        uint32_t word = 0;
        goal("Rainbow Bridge", goals.Bridge);
        if (goals.Key.What == O::Needs::Triforces) {
            (void)bus.Read32(PiecesWord, &word);
            add("Triforce Pieces", std::to_string(word) + " / " + std::to_string(goals.Key.Count));
        } else goal("Ganon's Boss Key", goals.Key);
        if (rules[O::Notes]) {
            constexpr const char* notes[] = {"A", "up", "down", "left", "right"};
            const unsigned has = Notes(bus);
            std::string text;
            for (unsigned i = 0; i < std::size(notes); ++i) if (has >> i & 1U) text += (text.empty() ? "" : ", ") + std::string(notes[i]);
            add("Ocarina notes", text.empty() ? "None" : text);
        }
        for (unsigned i = 0; rules[O::SilverRupees] && i < std::size(O::SilverPuzzles); ++i)
            if (const unsigned all = Logic::SilversIn(master ? Logic::MqMap : Logic::NormalMap, i), has = all ? Silvers(bus, i) : 0U; has)
                add(O::SilverPuzzles[i], std::to_string(has) + " / " + std::to_string(all));
        // Maps and compasses, once Link has them
        for (unsigned dungeon = 0; rules.Chosen(O::GuideHints) && dungeon < 14; ++dungeon) {
            const unsigned area = Hints::AreaOfDungeon(dungeon);
            uint8_t has = 0;
            if (!area || !bus.Read8(Save + 0xc0 + dungeon, &has)) continue;
            const auto& told = Told();
            if ((has & MapBit) && rules.Has(O::GuideHints, O::MapPlace) && rules[O::DungeonDoors] && told.Doors[area - Logic::FirstDungeon])
                add(Logic::AreaNames[area], Logic::AreaNames[told.Doors[area - Logic::FirstDungeon]]);
            if ((has & CompassBit) && rules.Has(O::GuideHints, O::CompassBoss) && rules[O::BossDoors] && told.Lairs[area - Logic::FirstDungeon].size())
                add(Logic::AreaNames[area], told.Lairs[area - Logic::FirstDungeon]);
            for (unsigned i = 0; (has & CompassBit) && rules.Has(O::GuideHints, O::CompassReward) && i < told.Rewards.size(); ++i)
                if (told.Rewards[i] == area) add(Logic::AreaNames[area], O::RewardItems[i]);
        }
    }
};
inline Handover Hands;

} // namespace Oot3dA32Window::Randomizer
