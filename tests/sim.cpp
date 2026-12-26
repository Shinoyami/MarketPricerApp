// Stands in for the game: a hidden window named like the game's, and made-up items laid out in memory the way
// data/offsets.txt says. Written independently of Game.h, from the numbers alone.
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
using P = uintptr_t;
#pragma section(".codex", read, execute)
__declspec(allocate(".codex")) unsigned char g_code[4096] = { 1 };
static P g_states, g_dummy; static uint32_t g_area = 6; static int g_cull = 0;

struct Block { std::vector<uint64_t> raw; explicit Block(size_t n) : raw(n / 8 + 1) {} };
static std::deque<Block> g_blocks;
static P New(size_t n = 0x900) { g_blocks.emplace_back(n); return reinterpret_cast<P>(g_blocks.back().raw.data()); }
template <class T> static void Put(P at, T v) { std::memcpy(reinterpret_cast<void*>(at), &v, sizeof(v)); }
static void PutVec(P at, const void* data, size_t bytes) { const P b = New(bytes + 8); std::memcpy(reinterpret_cast<void*>(b), data, bytes); Put(at, b); Put(at + 8, b + bytes); Put(at + 16, b + bytes); }
template <class T> static void PutVec(P at, const std::vector<T>& v) { PutVec(at, v.data(), v.size() * sizeof(T)); }
static P Wide(const std::wstring& s) { const P b = New(s.size() * 2 + 2); std::memcpy(reinterpret_cast<void*>(b), s.c_str(), s.size() * 2 + 2); return b; }
static void PutStr(P at, const std::wstring& s) { if (s.size() < 8) { std::memcpy(reinterpret_cast<void*>(at), s.c_str(), s.size() * 2 + 2); Put<uint64_t>(at + 0x18, 7); } else { Put(at, Wide(s)); Put<uint64_t>(at + 0x18, s.size() | 7); } Put<uint64_t>(at + 0x10, s.size()); }
static P Chars(const char* s) { const P b = New(std::strlen(s) + 1); std::strcpy(reinterpret_cast<char*>(b), s); return b; }

struct M { const wchar_t* id; std::vector<int> v; int list = 1; };
struct Thing { const wchar_t *path, *base; int rarity = -1; bool known = true; int stack = 1, level = 0; std::vector<M> mods; const wchar_t* name = nullptr; const wchar_t* art = nullptr; bool corrupted = false; };
static P Entity(const wchar_t* path, const std::vector<std::pair<const char*, P>>& parts) {
    const P e = New(0x100), details = New(0x80), lookup = New(0x80);
    std::vector<P> at; struct Named { P name; int index, pad; }; std::vector<Named> names;
    for (const auto& [n, p] : parts) { Put(p + 8, e); names.push_back({ Chars(n), static_cast<int>(at.size()), 0 }); at.push_back(p); }
    PutVec(e + 0x10, at); PutVec(lookup + 0x28, names); PutStr(details + 8, path); Put(details + 0x28, lookup); Put(e + 8, details);
    return e;
}
static P Make(const Thing& t) {
    std::vector<std::pair<const char*, P>> parts;
    const P base = New(0x400), row = New(0x40); Put(row + 0x30, Wide(t.base)); Put(base + 0x10, row); parts.push_back({ "Base", base });
    if (t.rarity < 0) { const P s = New(0x40); Put(s + 0x18, t.stack); parts.push_back({ "Stack", s }); }
    else {
        const P m = New(0x600); Put<uint8_t>(m + 0x90, t.known); Put(m + 0x94, t.rarity);
        if (t.name) { const P word = New(0x20); Put(word + 4, Wide(t.name)); PutVec(m + 0x18, std::vector<P>{ word, 0 }); }
        for (int list = 0; list < 5; ++list) {
            std::vector<uint8_t> raw;
            for (const M& x : t.mods) if (x.list == list) { const size_t at = raw.size(); raw.resize(at + 0x40); const P one = New(0x40), r = New(0x10); Put(r, Wide(x.id)); PutVec(one, x.v); Put(one + 0x18, x.v[0]); Put(one + 0x28, r); std::memcpy(raw.data() + at, reinterpret_cast<void*>(one), 0x40); }
            if (!raw.empty()) PutVec(m + 0xA0 + list * 0x18, raw);
        }
        Put(m + 0x21C, t.level); Put<uint8_t>(m + 0x230, t.corrupted);   // made up: the client has to learn them
        parts.push_back({ "Mods", m });
    }
    if (std::wstring(t.path).find(L"Armours") != std::wstring::npos) { const P a = New(0x40), r = New(0x40); Put(a + 0x10, r); const int d[4]{ 0, 98, 34, 0 }; std::memcpy(reinterpret_cast<void*>(r + 0x10), d, 16); parts.push_back({ "Armour", a }); }
    if (t.art) { const P a = New(0x60); PutStr(a + 0x28, t.art); parts.push_back({ "RenderItem", a }); }
    return Entity(t.path, parts);
}
// An element of the interface. Positions are in the game's own units (1600 high).
static P g_manager = 0;   // of the interface: knows whose tooltip shows
static P Ui(P parent, float x, float y, float w, float h, bool visible = true) {
    const P e = New(); if (!g_manager) g_manager = New(0x1000); Put(e + 0x90, g_manager); Put(e + 8, e); Put(e + 0xB8, parent); Put(e + 0x100, x); Put(e + 0x104, y); Put(e + 0x118, 1.0f); Put<uint8_t>(e + 0x172, 2); Put(e + 0x270, w); Put(e + 0x274, h); Put<uint32_t>(e + 0x168, visible ? 1u << 11 : 0u);
    if (parent) { P* v = reinterpret_cast<P*>(parent + 0x10); std::vector<P> kids(reinterpret_cast<P*>(v[0]), reinterpret_cast<P*>(v[1])); kids.push_back(e); PutVec(parent + 0x10, kids); }
    return e;
}
static P Tile(P parent, float x, float y, int w, int h, const Thing& t) { const P e = Ui(parent, x * 78, y * 78, w * 78.f, h * 78.f); const P item = Make(t); Put(e + 0x4E0, item); return item; }

static void Pattern(size_t& at, const char* text, P target) {
    size_t mark = 0; const size_t start = at;
    for (const char* s = text; *s;) { if (*s == ' ') ++s; else if (*s == '^') { mark = at; ++s; } else { g_code[at++] = *s == '?' ? 0x11 : static_cast<unsigned char>(std::strtoul(std::string(s, 2).c_str(), nullptr, 16)); s += 2; } }
    const int32_t rel = static_cast<int32_t>(target - reinterpret_cast<P>(g_code + mark + 4)); std::memcpy(g_code + mark, &rel, 4);
    at += 16 - (at - start) % 16;
}

int main(int argc, char** argv) {
    const bool controller = argc > 1 && !std::strcmp(argv[1], "controller");
    WNDCLASSW c{}; c.lpfnWndProc = DefWindowProcW; c.lpszClassName = L"sim"; RegisterClassW(&c);
    const HWND w = CreateWindowW(L"sim", L"Path of Exile 2", WS_POPUP, 0, 0, 1600, 900, nullptr, nullptr, nullptr, nullptr);
    DWORD was; VirtualProtect(g_code, sizeof(g_code), PAGE_EXECUTE_READWRITE, &was);
    size_t at = 64;
    Pattern(at, "48 39 2D ^ ?? ?? ?? ?? 0F 85 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B F8 48 89 44 24 50", reinterpret_cast<P>(&g_states));
    Pattern(at, "FF 05 ^ ?? ?? ?? ?? 49 8B 14 24 44 0F B6 8A", reinterpret_cast<P>(&g_area));
    Pattern(at, "2B 0D ?? ?? ?? ?? 8B 05 ?? ?? ?? ?? 2B 05 ^ ?? ?? ?? ?? 0F 57 FF", reinterpret_cast<P>(&g_cull));

    const Thing divine{ L"Metadata/Items/Currency/CurrencyModValues", L"Divine Orb", -1, true, 7 }, chaos{ L"Metadata/Items/Currency/CurrencyRerollRare", L"Chaos Orb", -1, true, 20 };
    const Thing ring{ L"Metadata/Items/Rings/FourRing4", L"Sapphire Ring", 2, true, 1, 81, { { L"IncreasedLife8", { 95 } }, { L"FireResist6", { 33 } }, { L"ItemFoundRarityIncrease3", { 17 } } } };
    const Thing magic{ L"Metadata/Items/Rings/FourRing3", L"Ruby Ring", 1, false, 1, 78, { { L"FireResist6", { 33 } } } };
    const Thing head{ L"Metadata/Items/Belts/FourBelt9", L"Heavy Belt", 3, true, 1, 80, {}, L"Headhunter" };
    const Thing sovereign{ L"Metadata/Items/Jewels/JewelDiamond", L"Diamond", 3, true, 1, 82, { { L"UniqueConquerorJewelLesserAffinity1", { 14 } }, { L"UniqueConquerorJewelModerateAffinity1", { 26 } }, { L"UniqueConquerorJewelGreaterAffinity1", { 9 } } }, L"Pale Sovereign's Demand" };
    const Thing timeless{ L"Metadata/Items/Jewels/JewelDiamond", L"Diamond", 3, true, 1, 82, { { L"UniqueJewelAlternateTreeInRadiusKalguur", { 6, 6417, 2 } } }, L"Heroic Tragedy" };
    const Thing hybrid{ L"Metadata/Items/Armours/Gloves/FourGlovesStr1", L"Stocky Mitts", 3, true, 1, 82, { { L"UniqueNonChannellingSpellLifeCostCritAndDamagePerLife1", { 5, 6, 7 } }, { L"IncreasedLife8", { 95 } } }, L"Lochtonial Caress" };
    const Thing unknown{ L"Metadata/Items/Amulets/FourAmulet8", L"Stellar Amulet", 3, false, 1, 80, {}, nullptr, L"Art/2DItems/Amulets/Uniques/Astramentis.dds" };
    const Thing body{ L"Metadata/Items/Armours/BodyArmours/FourBodyStr2", L"Fur Plate", 2, true, 1, 82, { { L"LocalIncreasedPhysicalDamageReductionRatingPercent5", { 70 } }, { L"IncreasedLife8", { 101 } } }, nullptr, nullptr, true };
    const Thing gem{ L"Metadata/Items/Gems/SkillGemUncut", L"Uncut Skill Gem (Level 19)" };

    const Thing plain{ L"Metadata/Items/Rings/FourRing1", L"Iron Ring", 0, true, 1, 12 };

    const P root = Ui(0, 0, 0, 2844, 1600);
    const P left = Ui(root, 0, 0, 990, 1600), right = Ui(root, 1854, 0, 990, 1600);
    const P worn = Ui(right, 200, 100, 400, 700), bag = Ui(right, 27, 900, 936, 390);
    const P belt = Tile(worn, 1, 6, 2, 1, head);
    std::vector<P> carried(60); const auto carry = [&](int slot, P item) { const P e = New(0x20); Put(e, item); carried[slot] = e; };
    carry(0, Tile(bag, 0, 0, 1, 1, divine)); Tile(bag, 1, 0, 1, 1, chaos); Tile(bag, 2, 0, 1, 1, ring); Tile(bag, 3, 0, 1, 1, magic); Tile(bag, 4, 0, 2, 3, body); Tile(bag, 6, 0, 1, 1, gem);
    Ui(bag, 0, 0, 50, 50, false);
    // A stash list that scrolls: 2000 high in a window of 1000, the bar's handle half way down.
    const P frame = Ui(left, 27, 200, 936, 1000); Ui(frame, 0, 0, 10, 10); const P content = Ui(frame, 0, 0, 900, 2000), bar = Ui(frame, 905, 0, 20, 1000); Ui(bar, 2, 250, 16, 500);
    Tile(content, 0, 0, 1, 1, chaos); Tile(content, 0, 8, 1, 1, chaos); Tile(content, 2, 9, 1, 1, unknown); Tile(content, 4, 9, 1, 1, plain); { const P e = Ui(content, 5 * 78.f, 9 * 78.f, 78, 78); const std::string_view mode = argc > 1 ? argv[1] : ""; Put(e + 0x4E0, Make(mode == "sovereign" ? sovereign : mode == "timeless" ? timeless : mode == "hybrid" ? hybrid : ring)); if (controller) Put(g_manager + 0x850, e); } Tile(content, 1, 24, 1, 1, divine);   // the last out of view
    // "device": the map device stands where the stash does; "device2": in an inventory of the character; "gems": the skill gems.
    const Thing map{ L"Metadata/Items/Maps/MapKeyTier15", L"Waystone (Tier 15)", 2, true, 1, 80 }, tablet{ L"Metadata/Items/TowerAugment/BreachAugment", L"Breach Tablet", 1, true, 1, 80 };
    const bool device2 = argc > 1 && !std::strcmp(argv[1], "device2"), device = device2 || (argc > 1 && !std::strcmp(argv[1], "device")), gems = argc > 1 && !std::strcmp(argv[1], "gems");
    std::vector<P> slotted;
    if (device || gems) {
        PutVec(left + 0x10, std::vector<P>{}); const P slots = Ui(left, 300, 700, 400, 200);
        for (int i = 0; i < 3; ++i) { const P e = New(0x20); Put(e, Tile(slots, i, 0, 1, 1, gems ? divine : i ? tablet : map)); slotted.push_back(e); }
        if (device) slotted.pop_back(), Tile(slots, 0, 1, 1, 1, tablet);
    }
    if (!controller) { Put(root + 0x710, left); Put(root + 0x718, right); }
    // The Ritual window: the 13th child of the 80th child.
    P ritual = 0; for (int i = 2; i <= 80; ++i) ritual = Ui(root, 1000, 300, 700, 500, i == 80); P grid = 0; for (int i = 0; i <= 13; ++i) grid = Ui(ritual, 50, 100, 600, 300, i == 13);
    Tile(grid, 0, 0, 1, 1, divine); Tile(grid, 2, 0, 1, 1, ring);
 
    // The hideout merchant's "Manage Shop" window, at a place nobody knows, and a picture of an item that is no cell.
    if (argc > 1 && !std::strcmp(argv[1], "hideout")) {
        const P manage = Ui(root, 100, 100, 960, 1300), inner = Ui(manage, 0, 200, 0, 0), cells = Ui(inner, 12, 0, 936, 936);
        Tile(cells, 0, 0, 1, 1, divine); Tile(cells, 3, 1, 1, 1, ring); Tile(cells, 5, 2, 1, 1, head); Put<uint32_t>(left + 0x168, 0);
        const P big = Ui(root, 1300, 50, 500, 700); Put(big + 0x4E0, Make(head));
    }

    // The Runeshape panel, scrolled by half a row, below the interface; "runes2": the interface has a parent of its own; "runes3": after 4 seconds the game shows another one built anew, and the first never again.
    const bool runes2 = argc > 1 && !std::strcmp(argv[1], "runes2"), runes3 = argc > 1 && !std::strcmp(argv[1], "runes3"), runes = runes2 || runes3 || (argc > 1 && !std::strcmp(argv[1], "runes"));
    if (runes) {
        Put<uint32_t>(left + 0x168, 0); Put<uint32_t>(ritual + 0x168, 0);
        if (runes2) { const P top = Ui(0, 0, 0, 2844, 1600); PutVec(top + 0x10, std::vector<P>{ root }); Put(root + 0xB8, top); }
        P windows[2]{};
        for (const bool again : { false, true }) {
            if (again && !runes3) break;
            const P window = Ui(root, 700, 200, 900, 1100, !again), caption = Ui(window, 200, 20, 500, 40); PutStr(caption + 0x358, L"Runeshape Combinations");
            const P body = Ui(window, 20, 100, 860, 900), view = Ui(body, 0, 0, 860, 900); Put(view + 0x10C, -50.0f);
            const P holder = Ui(view, 0, 0, 860, 4000), list = Ui(holder, 0, 0, 860, 4000);
            const std::pair<const wchar_t*, int> rows[] = { { L"1x Exalted Orb", 2 }, { L"10x Chaos Orb", 7 }, { L"1x Divine Orb", 4 }, { L"3x Orb of Augmentation", 2 }, { L"Unique Belt", 5 } };
            for (int i = 0; i < 40; ++i) {
                const auto& [text, n] = rows[i % 5]; const P row = Ui(list, 0, i * 100.0f, 860, 90, i < 30), label = Ui(row, 480, 30, 300, 30); PutStr(label + 0x358, text);
                for (int k = 0; k < n; ++k) Ui(row, 10 + k * 55.0f, 20, 50, 50);
            }
            windows[again] = window;
        }
        if (runes3) std::thread([a = windows[0], b = windows[1]] { Sleep(4000); Put<uint32_t>(a + 0x168, 0); Sleep(500); Put<uint32_t>(b + 0x168, 1u << 11); }).detach();
    }

    const P area = New(), server = New(), player = New(), bagList = New(0x300), wornList = New(0x300), hand = New(0x300);
    Put<uint8_t>(area + 0xD0, 79); Put(area + 0x5C8, server); PutVec(server + 0x48, std::vector<P>{ player });
    const int one[2]{ 1, 1 }; std::memcpy(reinterpret_cast<void*>(wornList + 0x150), one, 8); const P entry = New(0x20); Put(entry, belt); PutVec(wornList + 0x170, std::vector<P>{ entry });
    struct Row { int id, pad; P a, b; }; std::vector<Row> lists{ { 1, 0, bagList, bagList - 16 }, { 11, 0, wornList, wornList - 16 }, { 13, 0, hand, hand - 16 } };
    if (device2 || gems) { const P list = New(0x300); const int three[2]{ static_cast<int>(slotted.size()), 1 }; std::memcpy(reinterpret_cast<void*>(list + 0x150), three, 8); PutVec(list + 0x170, slotted); lists.push_back({ 110, 0, list, list - 16 }); }
    if (argc > 1 && !std::strcmp(argv[1], "tabs")) {   // the stash's own lists: the open tab, two closed ones and one for sale
        const auto list = [&](int number, int w, int h, const std::vector<P>& items) { const P l = New(0x300); const int box[2]{ w, h }; std::memcpy(reinterpret_cast<void*>(l + 0x150), box, 8); std::vector<P> cells(w * h); for (size_t i = 0; i < items.size(); ++i) { cells[i] = New(0x20); Put(cells[i], items[i]); } PutVec(l + 0x170, cells); lists.push_back({ number, 0, l, l - 16 }); };
        std::vector<P> open; P* kids = reinterpret_cast<P*>(content + 0x10); for (P* k = reinterpret_cast<P*>(kids[0]); k < reinterpret_cast<P*>(kids[1]); ++k) if (const P item = *reinterpret_cast<P*>(*k + 0x4E0)) open.push_back(item);
        Thing amulet = ring; amulet.path = L"Metadata/Items/Amulets/FourAmulet8"; amulet.base = L"Stellar Amulet";
        list(165, 24, 24, open); list(171, 53, 4, { Make(divine), Make(chaos) }); list(172, 24, 24, { Make(amulet), Make(map) }); list(173, 12, 8, {}); list(-2147483645, 12, 12, { Make(head) });
    }
    PutVec(player + 0x320, lists);
    const int size[2]{ 12, 5 }; std::memcpy(reinterpret_cast<void*>(bagList + 0x150), size, 8); PutVec(bagList + 0x170, carried); std::memcpy(reinterpret_cast<void*>(hand + 0x150), one, 8); PutVec(hand + 0x170, std::vector<P>{ 0 });
    // Three drops and a monster in the tree of entities.
    const P head2 = New(0x40); Put<uint8_t>(head2 + 0x19, 1); Put(area + 0x750, head2); P up = head2;
    const auto node = [&](uint32_t id, P e) { const P n = New(0x40); Put(n, head2); Put(n + 8, up); Put(n + 0x10, head2); Put(n + 0x20, id); Put(n + 0x28, e); if (up == head2) Put(head2 + 8, n); else Put(up + (id % 2 ? 0x10 : 0), n); up = n; };
    int id = 10; const std::pair<const Thing*, float> drops[] = { { &divine, -0.3f }, { &unknown, 0.0f }, { &ring, 0.3f } };
    P life[4];   // a normal, a magic, a rare one and a friend, all near
    for (int i = 0; i < 4; ++i) {
        const P look = New(0x300), magic = New(0x300), place = New(0x300); life[i] = New(0x400);
        Put(look + 0x138, 5.0f * i); Put(life[i] + 0x1DC, 1000); Put(life[i] + 0x1E0, 1000); Put(magic + 0x144, i % 3); Put<uint8_t>(place + 0x1E0, i == 3 ? 1 : 0);
        node(id++, Entity(L"Metadata/Monsters/Zombie", { { "Render", look }, { "Life", life[i] }, { "ObjectMagicProperties", magic }, { "Positioned", place } }));
    }
    const P me = New(0x300); PutStr(me + 0x1B0, L"Somebody"); Put<uint32_t>(me + 0x1E0, 2000000000u); Put<uint8_t>(me + 0x20C, 92);
    Put(area + 0x5E8, Entity(L"Metadata/Characters/Str/StrFour", { { "Player", me }, { "Render", New(0x300) } })); Put<uint32_t>(area + 0x12C, 0xABCD1234u);
    for (const auto& [t, x] : drops) { const P box = New(0x40), look = New(0x300); Put(box + 0x28, Make(*t)); Put(look + 0x138, x); Put(look + 0x13C, 0.25f); Put(look + 0x140, 0.0f); node(id++, Entity(L"Metadata/MiscellaneousObjects/WorldItem", { { "WorldItem", box }, { "Render", look } })); }

    if (runes) {   // four stations: a rune in the first of two holes, one without a rune, one done, one with its recipe fixed
        const auto name = [&](const wchar_t* t) { const P row = New(0x90); Put(row, Wide(t)); return row; };
        for (int i = 0; i < 4; ++i) {
            const P station = New(0x200), node1 = New(0x20), other = New(0x20), machine = New(0x200), icon = New(0x40), look = New(0x300); Put(look + 0x138, 5.0f);
            Put(station + 0x38, i == 3 ? 4 : 2); Put(station + 0x3C, 0); if (i != 1) Put(station + 0x28, name(i == 3 ? L"Tempest" : L"Adaptive")); PutVec(station + 0x40, std::vector<int>{ 1 });
            if (i == 3) { Put<uint8_t>(station + 0x5C, 1); Put(station + 0x60, name(L"7SlotChaosOrb10")); }
            Put(other, New(0x400) + 0x200); Put(node1, station + 0xA0); PutVec(machine + 0x20, std::vector<P>{ other, node1 }); Put(icon + 0x10, i == 2 ? 1 : 0);
            const P e = Entity(L"Metadata/MiscellaneousObjects/Expedition2/Expedition2Encounter", { { "Render", look }, { "StateMachine", machine }, { "MinimapIcon", icon } }); Put(station + 0x10, e); node(id++, e);
        }
    }
    const P game = New(0x1000), world = New(), input = New(), details = New(), arearow = New(0x40), states = New(0x200);
    Put(game + 0x290, area); Put(game + 0x328, world); Put(game + 0x300, input); Put(game + 0x308, root); Put<uint8_t>(input + 0x290, controller);
    float m[16]{ 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 }; std::memcpy(reinterpret_cast<void*>(world + 0x98 + 0xF8), m, 64);
    Put(world + 0x98, details); Put(details + 0xA8, arearow); const bool home = argc > 1 && (!std::strcmp(argv[1], "hideout") || !std::strcmp(argv[1], "home")); Put(arearow, Wide(home ? L"HideoutFelled" : L"MapVaalCity")); Put(arearow + 8, Wide(home ? L"Felled Hideout" : L"Vaal City"));
    for (int i = 0; i < 13; ++i) Put(states + 0x50 + i * 16, i == 4 ? game : New(0x20));
    PutVec(states + 0x10, std::vector<P>{ game, 0 });
    g_states = states;
    std::printf("ready\n"); std::fflush(stdout);
    // "farm": later the stash closes, three monsters die, the backpack gains two items and experience comes in.
    const bool farm = argc > 1 && !std::strcmp(argv[1], "farm");
    if (farm) { Put<uint32_t>(left + 0x168, 0); SetTimer(w, 1, 9000, nullptr); }
    for (MSG msg; GetMessageW(&msg, nullptr, 0, 0) > 0;) {
        if (msg.message == WM_TIMER && msg.wParam == 1) {
            KillTimer(w, 1);
            for (int i = 0; i < 3; ++i) Put(life[i] + 0x1E0, 0);
            Put<uint32_t>(me + 0x1E0, 2000500000u);
            Thing more = divine; more.stack = 2; carry(30, Make(more)); carry(31, Make(head)); PutVec(bagList + 0x170, carried);
        }
        DispatchMessageW(&msg);
    }
    for (MSG msg; GetMessageW(&msg, nullptr, 0, 0) > 0;) DispatchMessageW(&msg);
    return IsWindow(w);
}
