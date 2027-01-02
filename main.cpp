// Market Pricer without PoE Fixer: a transparent window over the game that runs the same plugin and gives it what the
// plugin asks its host for. The game is only read, never written to, and gets no input from here.
#define NOMINMAX
#include "Game.h"
#include "Prices.h"
#include "plugin_sdk/PluginSDK.h"
#include "imgui/imgui.h"
#include "imgui_impl_dx11.h"
#include "Look.h"
#include "Online.h"
#include "imgui_impl_win32.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#pragma comment(lib, "ole32")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
namespace fs = std::filesystem;

static constexpr const char* kVersion = VERSION;
static constexpr const wchar_t* kGames[] = { L"PathOfExile.exe", L"PathOfExileSteam.exe", L"PathOfExileEGS.exe", L"PathOfExile_x64.exe", L"PathOfExile_x64Steam.exe", L"PathOfExile_KG.exe" };
static constexpr int kHotkey = 1;
static constexpr UINT kTray = WM_APP + 1;

static Game g_game;
static std::unique_ptr<Prices> g_prices;
static fs::path g_home;
static HWND g_window = nullptr, g_gameWindow = nullptr;
static std::wstring g_testGame;       // --test: another process stands in for the game
static bool g_menu = true, g_quit = false, g_drag = false;
static bool g_shown = false, g_raise = false;   // g_raise: to the front, asked for by the player
static bool g_trial = false;                    // --window: the test says which window is in front
static HWND Front() { return g_trial ? static_cast<HWND>(GetPropW(g_window, L"front")) : GetForegroundWindow(); }
static ULONGLONG g_left = 0;                    // when another program was brought to the front
static Game::Frame g_frame;
static int g_testTab = -1;
static std::unordered_map<void*, bool> g_layer;   // the plugins that show a window to click on over the game
static std::string g_drawing;          // the plugin that draws now
static std::mutex g_logLock;

static void Log(const char* level, const std::string& text) {
    const std::lock_guard lock(g_logLock);
    static std::ofstream f(g_home / "client.log", std::ios::binary | std::ios::trunc);
    static int left = 5000;
    if (left-- <= 0) return;
    SYSTEMTIME t; GetLocalTime(&t);
    char when[16]; std::snprintf(when, sizeof(when), "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    f << when << level << ' ' << text << std::endl;
}

// ---- What the plugin is given ----

// Texts with an address that stays: the plugin reads them back through memory.read_string.
static std::mutex g_poolLock;
static std::unordered_set<std::string> g_pool;
static std::unordered_set<uintptr_t> g_poolAt;
static uintptr_t Keep(const std::string& s) {
    const std::lock_guard lock(g_poolLock);
    const auto at = reinterpret_cast<uintptr_t>(g_pool.insert(s).first->c_str());
    g_poolAt.insert(at);
    return at;
}
static size_t Give(const std::string& s, char* to, size_t size) {
    if (to && size) { const size_t n = (std::min)(s.size(), size - 1); std::memcpy(to, s.data(), n); to[n] = 0; }
    return s.size() + 1;
}
// The item itself, or what an entity on the ground holds.
static uintptr_t Inside(const Memory& m, uintptr_t at) {
    if (!g_game.Path(m, at).starts_with("Metadata/MiscellaneousObjects/WorldItem")) return at;
    const auto parts = g_game.Parts(m, at); const auto it = parts.find("WorldItem");
    return it == parts.end() ? 0 : m.Ptr(it->second + g_game.o["worlditem_item"]);
}
static std::optional<Item> ReadItem(uintptr_t at) { const auto s = g_game.Now(); return s ? g_game.Read(s->mem, Inside(s->mem, at)) : std::nullopt; }
static bool PriceOf(const std::string& name, PriceResultAbi& out) {
    out = {};
    Price p;
    if (name.empty() || !g_prices->Find(name, p)) return false;
    const auto st = g_prices->Get();
    out.found = 1;
    out.chaos = static_cast<float>(p.chaos);
    out.divine = st.divine > 0 ? static_cast<float>(p.chaos / st.divine) : 0;
    out.exalt = st.exalted > 0 ? static_cast<float>(p.chaos / st.exalted) : 0;
    strcpy_s(out.category, p.category.c_str());
    return true;
}
static InventoryAbi GridOf(const Grid& g) {
    InventoryAbi a{};
    a.inventory_id = g.id; a.address = 0x10000 + g.id; a.server_request_counter = 1; a.grid_valid = 1;
    a.grid_screen_x = g.rect.x; a.grid_screen_y = g.rect.y;
    a.cell_size = g_frame.height / 20.5f;
    a.total_boxes_x = (std::max)(1, static_cast<int>(g.rect.w / a.cell_size + 0.5f)); a.total_boxes_y = (std::max)(1, static_cast<int>(g.rect.h / a.cell_size + 0.5f));
    return a;
}
// A tab of the stash that no window shows as such.
static InventoryAbi TabOf(const Bag& b) { InventoryAbi a{}; a.inventory_id = b.id; a.total_boxes_x = b.w; a.total_boxes_y = b.h; a.address = b.at; a.server_request_counter = 1; return a; }
static const Bag* TabById(const Seen& s, int id) { if (s.tabs) for (const Bag& b : *s.tabs) if (b.id == id) return &b; return nullptr; }
static void GiveTab(const Bag& b, PsdkInventoryItemVisitorFn cb, void* ud) {
    for (size_t n = 0; n < b.items.size(); ++n) {
        const Item& t = b.items[n];
        InventoryItemAbi i{};
        i.address = t.at; i.slot_x = b.cells[n] % b.w; i.slot_y = b.cells[n] / b.w; i.width = i.height = 1; i.stack_count = t.stack; i.rarity = t.rarity; i.item_level = t.level; i.required_level = t.required;
        i.is_identified = t.identified; i.is_corrupted = t.corrupted; i.is_currency = t.rarity < 0;
        i.path_addr = Keep(t.path); i.base_type_name_addr = Keep(t.base); i.unique_name_addr = Keep(t.unique);
        if (!cb(&i, ud)) return;
    }
}
static const Grid* GridById(const Seen& s, int id) { for (const Grid& g : s.grids) if (g.id == id) return &g; return nullptr; }
static void GiveItems(const Grid& g, PsdkInventoryItemVisitorFn cb, void* ud) {
    const float cell = g_frame.height / 20.5f;
    for (const Tile& t : g.tiles) {
        InventoryItemAbi i{};
        i.address = t.item.at;
        i.slot_x = static_cast<int>(std::lround(t.cell.x / cell)); i.slot_y = static_cast<int>(std::lround(t.cell.y / cell));
        i.width = (std::max)(1, static_cast<int>(t.cell.w / cell + 0.5f)); i.height = (std::max)(1, static_cast<int>(t.cell.h / cell + 0.5f));
        i.stack_count = t.item.stack; i.rarity = t.item.rarity; i.item_level = t.item.level; i.required_level = t.item.required;
        i.is_identified = t.item.identified; i.is_corrupted = t.item.corrupted; i.is_currency = t.item.rarity < 0;
        i.path_addr = Keep(t.item.path); i.base_type_name_addr = Keep(t.item.base); i.unique_name_addr = Keep(t.item.unique);
        i.screen_x = t.rect.x; i.screen_y = t.rect.y; i.screen_w = t.rect.w; i.screen_h = t.rect.h; i.screen_valid = 1;
        if (!cb(&i, ud)) return;
    }
}
static const char* NameOf(int id) {
    switch (id) { case Game::kInventory: return "MainInventory1"; case Game::kStash: return "StashInventoryId"; case Game::kRitual: return "RitualShop"; case Game::kShop: return "NpcShop"; case Game::kBox: return "ItemContainer"; case Game::kMerchant: return "MerchantTab"; default: return ""; }
}
// The rewards of a Runeshape station, the dearest first.
struct Offer { const Runes::Recipe* recipe; float each = 0; bool priced = false; };
static std::vector<Offer> OffersOf(const Station& s) {
    std::vector<Offer> out;
    for (const Runes::Recipe* r : g_game.runes.Offers(s, g_frame.level)) { PriceResultAbi p; Offer o{ r }; o.priced = PriceOf(r->name, p); o.each = p.chaos; out.push_back(o); }
    std::stable_sort(out.begin(), out.end(), [](const Offer& a, const Offer& b) { return a.each * a.recipe->count > b.each * b.recipe->count; });
    if (s.plain && out.size() > 10) out.resize(10);   // offers nearly every recipe there is
    return out;
}
static const std::vector<Offer>& Offers(const Station& s) {   // asked for on every frame
    struct Kept { std::string key; std::vector<Offer> offers; };
    static std::map<uint32_t, Kept> kept;
    if (kept.size() > 200) kept.clear();
    const std::string key = std::to_string(g_prices->Get().revision) + " " + std::to_string(g_frame.area) + " " + std::to_string(g_frame.level) + " " + std::to_string(s.holes) + " " + std::to_string(s.rune) + " " + std::to_string(s.place) + " " + s.fixed;
    Kept& k = kept[s.id];
    if (k.key != key) { k.key = key; k.offers = OffersOf(s); }
    return k.offers;
}
static Game::Places g_places;   // where elements lie in this frame
static int32_t ScreenRect(uintptr_t at, float* x, float* y, float* w, float* h) {
    const auto s = g_game.Now();
    const auto r = s ? g_game.Where(s->mem, g_frame, at, g_places) : std::nullopt;
    if (!r) return 0;
    *x = r->x; *y = r->y; *w = r->w; *h = r->h;
    return 1;
}
static int64_t __stdcall Nothing() { return 0; }

static HostAbi MakeHost(ID3D11Device* device) {
    HostAbi h{};
    static_assert(sizeof(h) % sizeof(void*) == 0);
    auto* all = reinterpret_cast<void**>(&h);
    for (size_t i = 0; i < sizeof(h) / sizeof(void*); ++i) all[i] = reinterpret_cast<void*>(&Nothing);
    h.version = PLUGIN_SDK_VERSION; h.size_bytes = sizeof(HostAbi); h.d3d_device = device; h.imgui_context = ImGui::GetCurrentContext();
    h.game.get_snapshot = [](SnapshotAbi* o) {
        *o = {};
        o->game_state = g_frame.state; o->current_area_level = g_frame.level; o->is_town = g_frame.town; o->is_hideout = g_frame.hideout;
        o->is_attached = o->is_window_valid = g_frame.attached; o->game_window_foreground = GetForegroundWindow() == g_gameWindow;
        o->screen_width = static_cast<int>(g_frame.width); o->screen_height = static_cast<int>(g_frame.height);
        o->last_update_time = GetTickCount64(); o->area_change_counter = g_frame.area; o->game_window = g_gameWindow;
        o->area_name_addr = Keep(g_frame.areaId); o->area_hash_addr = Keep(g_frame.areaHash);
        o->world_to_grid_convertor = Game::kGrid;
        o->player.address = g_frame.player; o->player.is_valid = g_frame.player != 0; o->player.entity_type = PSDK_ENTITY_TYPE_PLAYER; o->player.entity_subtype = PSDK_ENTITY_SUBTYPE_PLAYER_SELF;
        o->player.world_x = g_frame.px; o->player.world_y = g_frame.py; o->player.world_z = g_frame.pz; o->player.grid_x = g_frame.px / Game::kGrid; o->player.grid_y = g_frame.py / Game::kGrid;
        o->player_components.player = g_frame.playerPart;
        o->vitals.is_town_or_hideout = g_frame.town || g_frame.hideout; o->vitals.is_valid = g_frame.inGame;
        std::memcpy(o->world_to_screen_matrix, g_frame.matrix, sizeof(g_frame.matrix));
        if (const auto s = g_game.Now()) o->process_id = s->mem.Pid();
    };
    h.game.get_state = [] { return static_cast<int32_t>(g_frame.state); };
    h.game.is_attached = [] { return static_cast<int32_t>(g_frame.attached); };
    h.game.is_in_game = [] { return static_cast<int32_t>(g_frame.inGame); };
    h.game.is_foreground = [] { return static_cast<int32_t>(GetForegroundWindow() == g_gameWindow); };
    h.game.is_menu_visible = [] { return static_cast<int32_t>(g_menu); };
    h.game.is_overlay_mode = [] { return int32_t{ 1 }; };
    h.game.get_game_window = [] { return g_gameWindow; };
    h.game.get_screen_size = [](float* w, float* t) { *w = g_frame.width; *t = g_frame.height; };

    h.entities.enumerate = [](PsdkEntityVisitorFn cb, void* ud) {
        const auto seen = g_game.Look();
        if (seen->area != g_frame.area) return;
        for (const Drop& d : seen->drops) {
            EntityInfoAbi e{}; ComponentAddressesAbi c{};
            e.id = d.id; e.address = d.at; e.entity_type = PSDK_ENTITY_TYPE_ITEM; e.entity_subtype = PSDK_ENTITY_SUBTYPE_WORLD_ITEM; e.is_valid = 1;
            e.world_x = d.x; e.world_y = d.y; e.world_z = d.z; e.grid_x = d.x / Game::kGrid; e.grid_y = d.y / Game::kGrid; e.path_addr = Keep("Metadata/MiscellaneousObjects/WorldItem");
            if (!cb(&e, &c, ud)) return;
        }
        for (const Monster& d : seen->monsters) {
            EntityInfoAbi e{}; ComponentAddressesAbi c{};
            e.id = d.id; e.address = d.at; e.entity_type = PSDK_ENTITY_TYPE_MONSTER; e.entity_subtype = PSDK_ENTITY_SUBTYPE_NONE; e.is_valid = 1; e.rarity = d.rarity;
            e.entity_state = d.friendly ? PSDK_ENTITY_STATE_MONSTER_FRIENDLY : PSDK_ENTITY_STATE_NONE;
            e.world_x = d.x; e.world_y = d.y; e.world_z = d.z; e.grid_x = d.x / Game::kGrid; e.grid_y = d.y / Game::kGrid; e.path_addr = Keep(d.path);
            const float away = std::hypot(d.x - g_frame.px, d.y - g_frame.py) / Game::kGrid;
            e.zone = away < 30 ? PSDK_NEARBY_INNER_CIRCLE : away < 120 ? PSDK_NEARBY_OUTER_CIRCLE : PSDK_NEARBY_FAR;
            if (!cb(&e, &c, ud)) return;
        }
    };
    h.get_world_item_inner = [](uintptr_t at, EntityInfoAbi* e, ComponentAddressesAbi* c) {
        *e = {}; *c = {};
        const auto s = g_game.Now(); const auto seen = g_game.Look();
        if (!s) return int32_t{ 0 };
        for (const Drop& d : seen->drops) {
            if (d.at != at) continue;
            const auto parts = g_game.Parts(s->mem, d.inner);
            if (parts.empty()) return int32_t{ 0 };
            const auto part = [&](const char* n) { const auto it = parts.find(n); return it == parts.end() ? uintptr_t{ 0 } : it->second; };
            e->address = d.inner; e->is_valid = 1; e->entity_type = PSDK_ENTITY_TYPE_ITEM; e->path_addr = Keep(g_game.Path(s->mem, d.inner));
            c->base = part("Base"); c->mods = part("Mods"); c->stack = part("Stack"); c->render = part("Render"); c->charges = part("Charges"); c->stats = part("Stats");
            return int32_t{ 1 };
        }
        return int32_t{ 0 };
    };
    h.components.read_stack = [](uintptr_t at, StackAbi* o) {
        *o = {};
        const auto s = g_game.Now();
        const int n = s ? s->mem.Get<int>(at + g_game.o["stack_count"]) : 0;
        if (n < 1 || n > 1000000) return int32_t{ 0 };
        o->current_size = n; o->valid = 1;
        return int32_t{ 1 };
    };
    h.components.read_player = [](uintptr_t at, PlayerAbi* o) {
        *o = {};
        const auto s = g_game.Now();
        const std::string name = s && at ? s->mem.String(at + g_game.o["player_name"], 64) : std::string();
        if (name.empty()) return int32_t{ 0 };
        o->xp = s->mem.Get<uint32_t>(at + g_game.o["player_xp"]); o->level = s->mem.Get<uint8_t>(at + g_game.o["player_level"]); o->name_addr = Keep(name); o->valid = 1;
        return int32_t{ 1 };
    };
    h.components.read_mods = [](uintptr_t at, ModsAbi* o) {
        *o = {};
        const auto s = g_game.Now();
        const int rarity = s ? s->mem.Get<int>(at + g_game.o["mods_rarity"], -1) : -1;
        if (rarity < 0 || rarity > 3) return int32_t{ 0 };
        o->rarity = rarity; o->is_identified = s->mem.Get<uint8_t>(at + g_game.o["mods_identified"]) != 0; o->valid = 1;
        return int32_t{ 1 };
    };
    h.render.world_to_screen = [](float x, float y, float z, float* sx, float* sy) { return static_cast<int32_t>(g_frame.inGame && g_game.ToScreen(g_frame, x, y, z, *sx, *sy)); };

    h.inventory.get = [](int32_t id, InventoryAbi* o) { const auto seen = g_game.Look(); const Grid* g = GridById(*seen, id); *o = g ? GridOf(*g) : InventoryAbi{}; return static_cast<int32_t>(g != nullptr); };
    h.inventory.enumerate = [](PsdkInventoryVisitorFn cb, void* ud) {   // the shops are asked for by their number
        for (const auto seen = g_game.Look(); const Grid& g : seen->grids) if (g.id != Game::kShop && g.id != Game::kBox && g.id != Game::kMerchant) { const InventoryAbi a = GridOf(g); if (!cb(&a, ud)) return; }
        if (const auto seen = g_game.Look(); seen->tabs) for (const Bag& b : *seen->tabs) { const InventoryAbi a = TabOf(b); if (!cb(&a, ud)) return; }
    };
    h.inventory.enumerate_items = [](int32_t id, PsdkInventoryItemVisitorFn cb, void* ud) { const auto seen = g_game.Look(); if (const Grid* g = GridById(*seen, id)) GiveItems(*g, cb, ud); else if (const Bag* b = TabById(*seen, id)) GiveTab(*b, cb, ud); };
    h.read_inventory_snapshot = [](int32_t id, InventoryAbi* o, uint64_t* stamp, uint64_t* area, PsdkInventoryItemVisitorFn cb, void* ud) {
        const auto seen = g_game.Look();
        if (id == 1 || id == 13) {   // what the character carries, whatever window is open
            for (const Bag& b : seen->bags) {
                if (b.id != id) continue;
                *o = {}; o->inventory_id = id; o->total_boxes_x = b.w; o->total_boxes_y = b.h; o->address = b.at; o->server_request_counter = 1;
                *stamp = seen->stamp; *area = seen->area;
                for (const Item& t : b.items) {
                    InventoryItemAbi i{};
                    i.address = t.at; i.width = i.height = 1; i.stack_count = t.stack; i.rarity = t.rarity; i.item_level = t.level; i.required_level = t.required; i.is_identified = t.identified; i.is_corrupted = t.corrupted; i.is_currency = t.rarity < 0;
                    i.path_addr = Keep(t.path); i.base_type_name_addr = Keep(t.base); i.unique_name_addr = Keep(t.unique);
                    if (!cb(&i, ud)) return int32_t{ 0 };
                }
                return int32_t{ 1 };
            }
            return int32_t{ 0 };
        }
        const Grid* g = GridById(*seen, id);
        if (!g) return int32_t{ 0 };
        *o = GridOf(*g); *stamp = seen->stamp; *area = seen->area; GiveItems(*g, cb, ud);
        return int32_t{ 1 };
    };
    h.inventory.get_name = [](int32_t id) { return NameOf(id); };
    h.inventory.read_item_rarity = [](uintptr_t at) { const auto i = ReadItem(at); return static_cast<int32_t>(i ? i->rarity : -1); };
    h.inventory.read_item_stack_count = [](uintptr_t at) { const auto i = ReadItem(at); return static_cast<int32_t>(i ? i->stack : 0); };
    h.inventory.read_item_base_type_name = [](uintptr_t at, char* b, size_t n) { const auto i = ReadItem(at); return i ? Give(i->base, b, n) : size_t{ 0 }; };
    h.inventory.read_item_unique_name = [](uintptr_t at, char* b, size_t n) { const auto i = ReadItem(at); return i && !i->unique.empty() ? Give(i->unique, b, n) : size_t{ 0 }; };
    h.inventory.read_item_path = [](uintptr_t at, char* b, size_t n) { const auto i = ReadItem(at); return i ? Give(i->path, b, n) : size_t{ 0 }; };
    h.inventory.read_item_mods_summary = [](uintptr_t at, ItemModsSummaryAbi* o) {
        *o = {};
        const auto i = ReadItem(at);
        if (!i || i->rarity < 0) return int32_t{ 0 };
        o->rarity = i->rarity; o->item_level = i->level; o->required_level = i->required; o->is_identified = i->identified; o->is_corrupted = i->corrupted; o->is_mirrored = i->mirrored; o->valid = 1;
        return int32_t{ 1 };
    };
    h.inventory.enumerate_item_mods_by_entity = [](uintptr_t at, PsdkModVisitorFn cb, void* ud) {
        const auto s = g_game.Now();
        if (!s) return;
        for (const Game::Rolled& r : g_game.Mods(s->mem, Inside(s->mem, at))) {
            ModAbi m{};
            m.id_addr = Keep(r.id); m.affix_name_addr = Keep("");
            m.name_addr = m.stat_key_addr = Keep(r.type && !r.type->lines.empty() ? r.type->lines[0].stat : r.id);   // an unknown modifier has no text, and is not searched
            if (r.type) {
                m.generation_type = r.type->generation ? r.type->generation : 3;
                if (!r.type->lines.empty()) {
                    const ModLine& l = r.type->lines[0];
                    const auto value = [&](int i) { return i >= 0 && static_cast<size_t>(i) < r.values.size() ? static_cast<float>(r.values[i]) : 0.0f; };
                    const bool plain = r.type->lines.size() > 1 && l.first != 0;   // of several lines the plugin wants the first two values as they are
                    m.value0 = value(plain ? 0 : l.first); m.value1 = value(plain || (l.second < 0 && l.first == 0) ? 1 : l.second);
                    g_game.texts.Seen(l, m.value0, m.value1);
                }
            } else m.value0 = r.values.empty() ? 0.0f : static_cast<float>(r.values[0]);
            if (!cb(&m, static_cast<PsdkModKind>(r.list), ud)) return;
        }
    };
    h.read_item_base_stats = [](uintptr_t at, int32_t* o) {
        const auto s = g_game.Now(); const auto d = s ? g_game.Defences(s->mem, Inside(s->mem, at)) : std::nullopt;
        if (!d) return int32_t{ 0 };
        std::copy(d->begin(), d->end(), o);
        return int32_t{ 1 };
    };
    h.format_stat_description = [](const char* key, float a, float b, char* o, int32_t n) {
        const std::string s = g_game.texts.Format(key ? key : "", a, b);
        if (s.empty() || n <= 0) return int32_t{ 0 };
        Give(s, o, static_cast<size_t>(n));
        return static_cast<int32_t>((std::min)(s.size(), static_cast<size_t>(n) - 1));
    };

    h.ui.read = [](uintptr_t at, UiElementAbi* o) {
        *o = {};
        const auto s = g_game.Now();
        if (!s) return int32_t{ 0 };
        const Game::Element e = g_game.Ui(s->mem, at);
        if (!e.ok) return int32_t{ 0 };
        o->parent_addr = e.parent; o->child_count = static_cast<int32_t>(g_game.Children(s->mem, at).size());
        o->relative_x = e.x; o->relative_y = e.y; o->position_mod_x = e.mx; o->position_mod_y = e.my;
        o->unscaled_width = e.w; o->unscaled_height = e.h; o->local_scale_multiplier = e.scale; o->flags = e.flags; o->scale_index = e.index;
        o->valid = 1; o->is_visible = e.Visible(); o->has_position_modifier = (e.flags >> 10) & 1; o->string_id_addr = at + g_game.o["ui_text"];
        return int32_t{ 1 };
    };
    h.ui.enumerate_children = [](uintptr_t at, PsdkUiChildVisitorFn cb, void* ud) { const auto s = g_game.Now(); if (!s) return; int i = 0; for (const Addr c : g_game.Children(s->mem, at)) if (!cb(c, i++, ud)) return; };
    h.ui.get_child_at = [](uintptr_t at, int32_t i) { const auto s = g_game.Now(); const auto kids = s ? g_game.Children(s->mem, at) : std::vector<Addr>(); return i >= 0 && static_cast<size_t>(i) < kids.size() ? kids[i] : uintptr_t{ 0 }; };
    h.ui.is_visible = [](uintptr_t at) { const auto s = g_game.Now(); if (!s) return int32_t{ 0 }; const auto e = g_game.Ui(s->mem, at); return static_cast<int32_t>(e.ok && e.Visible()); };
    h.ui.get_string_id = h.ui.get_text = [](uintptr_t at, char* b, size_t n) { const auto s = g_game.Now(); const std::string t = s ? g_game.Text(s->mem, at) : std::string(); return t.empty() ? size_t{ 0 } : Give(t, b, n); };
    h.ui.compute_screen_rect = ScreenRect;
    h.ui.get_game_ui_root = [] { return static_cast<uintptr_t>(g_frame.ui); };
    h.ui.get_ui_root = [] {   // plugins look for windows from its parent on: where the game's root has none, a child of it answers
        const auto s = g_game.Now();
        if (!s || !g_frame.ui || g_game.Ui(s->mem, g_frame.ui).parent) return static_cast<uintptr_t>(g_frame.ui);
        for (const Addr c : g_game.Children(s->mem, g_frame.ui)) if (g_game.Ui(s->mem, c).parent == g_frame.ui) return static_cast<uintptr_t>(c);
        return static_cast<uintptr_t>(g_frame.ui);
    };
    h.runeshape.enumerate_runeshapes = [](PsdkRuneshapeVisitorFn cb, void* ud) {
        static constexpr uint32_t colors[] = { 0xFF4FB4FF, 0xFFFFB04F, 0xFF6BE07A, 0xFFE07AD8, 0xFF5CE6F2, 0xFF6A6AFF, 0xFFF2E05C, 0xFFB8B8FF };
        const auto seen = g_game.Look();
        if (seen->area != g_frame.area) return;
        size_t i = 0;
        for (const Station& s : seen->stations) {
            const auto& offers = Offers(s);
            RuneshapeAbi r{};
            r.entity_id = s.id; r.color = colors[i++ % std::size(colors)]; r.is_unique = s.plain; r.hole_count = s.holes; r.completed = s.done;
            strcpy_s(r.anchor_name, g_game.runes.Name(s.rune).substr(0, 31).c_str());
            r.reward_count = static_cast<int32_t>(offers.size()); r.best_index = !offers.empty() && offers[0].priced ? 0 : -1;
            r.anchor_rune_idx = s.rune; r.anchor_pos = s.place;
            std::fill(std::begin(r.propagating_slots), std::end(r.propagating_slots), -1); std::fill(std::begin(r.best_runes), std::end(r.best_runes), -1);
            for (const int hole : s.spread) if (r.propagating_slot_count < 4) r.propagating_slots[r.propagating_slot_count++] = hole;
            if (r.best_index == 0) for (const int rune : offers[0].recipe->runes) if (r.best_rune_count < 12) r.best_runes[r.best_rune_count++] = rune;
            if (!cb(&r, ud)) return;
        }
    };
    h.runeshape.enumerate_rewards = [](uint64_t id, PsdkRuneshapeRewardVisitorFn cb, void* ud) {
        const auto seen = g_game.Look();
        for (const Station& s : seen->stations) {
            if (s.id != id) continue;
            for (const Offer& one : Offers(s)) {
                const auto& runes = one.recipe->runes;
                RuneshapeRewardAbi r{};
                strcpy_s(r.name, one.recipe->name.substr(0, 47).c_str());
                r.count = one.recipe->count; r.unit_chaos = one.each; r.total_chaos = one.each * r.count; r.priced = one.priced; r.recipe_size = static_cast<int32_t>(runes.size());
                std::string names;
                for (const int hole : s.spread) if (static_cast<size_t>(hole) < runes.size()) { names += (names.empty() ? "" : ", ") + g_game.runes.Name(runes[hole]); ++r.propagating_count; r.propagating_has_rare |= runes[hole] >= 23 && runes[hole] <= 32; }
                strcpy_s(r.propagating_runes, names.substr(0, 63).c_str());
                if (!cb(&r, ud)) return;
            }
            return;
        }
    };
    h.ui.get_cull_value = [] { return static_cast<int32_t>(g_frame.cull); };
    // Asked for the Runeshape panel alone: its recipe list, what that lies in, then the labels. The list, or its holder, is scrolled by the element around it.
    h.compute_screen_rects = [](const uintptr_t* at, int32_t count, PsdkScreenRectAbi* o) {
        const auto s = g_game.Now();
        Game::Places places; places.scrolled.assign(at, at + (std::min)(count, 2));
        int32_t n = 0;
        for (int32_t i = 0; i < count; ++i) { o[i] = {}; if (const auto r = s ? g_game.Where(s->mem, g_frame, at[i], places) : std::nullopt) { o[i] = { r->x, r->y, r->w, r->h, 1 }; ++n; } }
        return n;
    };
    h.gamepad_get_status = [](void*, GamepadStatusAbi* o) { if (!o || o->size_bytes < sizeof(GamepadStatusAbi)) return int32_t{ 0 }; o->status = PSDK_GAMEPAD_STATUS_IDLE; o->port = -1; o->controller_ui = g_frame.controller; o->requested = 0; return int32_t{ 1 }; };

    h.memory.read = [](uintptr_t at, void* to, size_t size) { const auto s = g_game.Now(); return static_cast<int32_t>(s && s->mem.Read(at, to, size)); };
    h.memory.read_string = [](uintptr_t at, char* b, size_t n) {
        bool own; { const std::lock_guard lock(g_poolLock); own = g_poolAt.count(at) != 0; }
        if (own) return Give(reinterpret_cast<const char*>(at), b, n);
        const auto s = g_game.Now(); const std::string t = s ? s->mem.Narrow(at, 256) : std::string();
        return t.empty() ? size_t{ 0 } : Give(t, b, n);
    };
    h.log.log = [](const char* level, const char* text) { Log(level, text); };
    h.prices.lookup_price = [](const char* name, PriceResultAbi* o) { return static_cast<int32_t>(PriceOf(name ? name : "", *o)); };
    h.lookup_price_icon = [](const char* name, char* path, int32_t n) {   // in a copy that has pictures: Resources/images/prices, by names.txt
        static const auto files = [] {
            std::unordered_map<std::string, std::string> all;
            const fs::path folder = g_home / "Resources" / "images" / "prices";
            std::ifstream f(folder / "names.txt", std::ios::binary);
            for (std::string line; std::getline(f, line);) if (const size_t tab = line.find('\t'); tab != std::string::npos) { const auto u = (folder / line.substr(tab + 1)).u8string(); all[line.substr(0, tab)] = std::string(u.begin(), u.end()); }
            return all;
        }();
        const auto it = name ? files.find(Texts::Lower(name)) : files.end();
        if (it == files.end() || !path || n <= static_cast<int32_t>(it->second.size())) return int32_t{ 0 };
        std::memcpy(path, it->second.c_str(), it->second.size() + 1);
        return int32_t{ 1 };
    };
    h.prices.get_rates = [](float* d, float* e) { const auto s = g_prices->Get(); *d = static_cast<float>(s.divine); *e = static_cast<float>(s.exalted); };
    h.prices.get_status = [](PriceStatusAbi* o) { const auto s = g_prices->Get(); *o = {}; o->loaded = s.count > 0; o->total_items = static_cast<int32_t>(s.count); o->divine_in_chaos = static_cast<float>(s.divine); o->exalted_in_chaos = static_cast<float>(s.exalted); o->cats_ok = s.count > 0; o->cats_pending = s.busy && !s.count; };
    h.get_prices_revision = [] { return 1 + g_prices->Get().revision; };
    h.lookup_price_by_item = [](uintptr_t at, PriceResultAbi* o, char* name, int32_t n) {
        PriceResultAbi r{};
        const auto i = ReadItem(at);
        if (name && n > 0) name[0] = 0;
        if (o) *o = {};
        if (!i) return int32_t{ -1 };
        const std::string& known = i->rarity == 3 ? i->unique : i->base;
        if (name && n > 0) Give(known, name, static_cast<size_t>(n));
        const bool found = PriceOf(known, r);
        if (o) *o = r;
        return static_cast<int32_t>(found);
    };
    h.enumerate_stash_tabs = [](int32_t domain, PsdkStashTabVisitorFn, void*, StashTabAbi* toggle) {   // open or not: the tabs themselves are not read
        if (toggle) { *toggle = {}; toggle->index = toggle->is_active = -1; toggle->name = ""; }
        return static_cast<int32_t>(domain == PSDK_STASH_DOMAIN_OWN ? g_game.Look()->stash ? 0 : -1 : domain == PSDK_STASH_DOMAIN_GUILD ? -1 : -2);
    };
    h.info_window_begin = [](void*, const InfoWindowDescAbi* d, uint8_t* open, InfoWindowFrameAbi* o) {
        if (!d || !d->window_id || (open && !*open)) return int32_t{ 0 };
        const bool own = d->legacy_x == -1 && d->legacy_y == -1;
        ImGui::SetNextWindowPos({ own ? d->default_x : d->legacy_x, own ? d->default_y : d->legacy_y + (std::strcmp(d->window_id, "runeshape") ? 0 : 160) }, ImGuiCond_FirstUseEver);   // below the farm counter
        if (d->default_w > 0 && d->default_h > 0) ImGui::SetNextWindowSize({ d->default_w, d->default_h }, ImGuiCond_FirstUseEver);
        const bool visible = ImGui::Begin(((d->title ? d->title : "") + std::string("###") + g_drawing + "." + d->window_id).c_str(), nullptr, d->imgui_flags | (g_menu ? 0 : ImGuiWindowFlags_NoInputs));
        if (o) { o->visible = visible; o->detached = 0; o->interactive = g_menu; }
        return int32_t{ 1 };
    };
    h.info_window_end = [](void*) { ImGui::End(); };
    h.overlay.set_wants_overlay_input = [](void* plugin, int32_t on) { g_layer[plugin] = on != 0; };
    h.get_ui_language = [](char* code, int32_t n, uint64_t* revision) { if (revision) *revision = 1; if (!code || n < 3) return int32_t{ 0 }; strcpy_s(code, n, "en"); return int32_t{ 2 }; };
    h.get_game_language = [](char* code, int32_t n, char* csd, int32_t m, uint64_t* revision) { if (revision) *revision = 1; if (!code || !csd || n < 3 || m < 8) return int32_t{ 0 }; strcpy_s(code, n, "en"); strcpy_s(csd, m, "English"); return int32_t{ 1 }; };
    return h;
}

// ---- The plugin ----
struct Plugin {
    std::string name, title;
    bool on = true, here = false;
    HMODULE dll = nullptr;
    PluginSDK::Plugin* it = nullptr;
    HostAbi host{};
    std::string version, problem;
    template <class F> F Get(const char* name) const { return reinterpret_cast<F>(GetProcAddress(dll, name)); }

    bool Load(const fs::path& folder, ID3D11Device* device) {
        dll = LoadLibraryW((folder / (name + ".dll")).c_str());
        if (!dll) { problem = name + ".dll could not be loaded"; return false; }
        const auto info = Get<PluginGetInfoFunc>("PluginSDK_GetInfo");
        const auto make = Get<PluginSDK::Plugin* (*)()>("CreatePlugin");
        const auto attach = Get<void (*)(PluginSDK::Plugin*, const HostAbi*, const char*)>("PluginSDK_AttachHost");
        if (!info || !make || !attach || info()->sdk_version != PLUGIN_SDK_VERSION || info()->imgui_version_num != IMGUI_VERSION_NUM) { problem = "This " + name + ".dll was made for another version of the client"; return false; }
        version = info()->version;
        host = MakeHost(device);
        it = make();
        const auto utf8 = folder.u8string();
        attach(it, &host, reinterpret_cast<const char*>(utf8.c_str()));
        Bind();
        if (on) it->OnEnable(false);
        return true;
    }
    void Bind() const { Get<void (*)(PluginSDK::Plugin*, void*)>("PluginSDK_BindImGui")(it, ImGui::GetCurrentContext()); }
    void Save() const { if (it && on) it->SaveSettings(); }
    void Switch(bool to) { if (!it || to == on) return; Bind(); if (!to) { it->SaveSettings(); it->OnDisable(); g_layer.clear(); } on = to; if (to) it->OnEnable(g_frame.attached); }
    void Draw() const { if (!it || !on) return; Bind(); g_drawing = name; const Look::Tight tight(name == "FarmCounter"); it->DrawUI(); }
    void Unload() {
        if (it) { if (on) { it->SaveSettings(); it->OnDisable(); } Get<void (*)(PluginSDK::Plugin*)>("DestroyPlugin")(it); it = nullptr; }
        if (dll) FreeLibrary(dll);
        dll = nullptr;
    }
};
static Plugin g_plugins[2] = { { "MarketPricer", "Market Pricer" }, { "FarmCounter", "Farm Counter" } };
static std::unique_ptr<Online::Updater> g_updater;
static bool g_restart = false;   // into the new version
static bool g_updateNow = false; // as soon as it is there
static ULONGLONG g_noticeUntil = 0;

// The key that opens and closes the window. It is taken only while the game or this window is in front: other programs keep it.
static UINT g_key = VK_INSERT, g_mods = 0;
static bool g_pick = false, g_pickBad = false, g_keyTaken = false;   // waiting for a new key; that one would be missing in the chat; another program has it
static std::string KeyName() {
    std::string s;
    for (const auto& [mod, name] : { std::pair{ MOD_CONTROL, "Ctrl + " }, { MOD_ALT, "Alt + " }, { MOD_SHIFT, "Shift + " } }) if (g_mods & mod) s += name;
    if (g_key == VK_INSERT) return s + "Insert";
    const UINT scan = MapVirtualKeyW(g_key, MAPVK_VK_TO_VSC_EX);
    const bool wide = (scan & 0xFF00) != 0 || (g_key >= VK_PRIOR && g_key <= VK_DOWN) || g_key == VK_DELETE;
    wchar_t name[64]{};
    if (!GetKeyNameTextW(static_cast<LONG>((scan & 0xFF) << 16 | (wide ? 1u << 24 : 0u)), name, 64)) return s + "key " + std::to_string(g_key);
    return s + Memory::Utf8(name);
}
static void SaveChoices() { nlohmann::json j; for (const Plugin& p : g_plugins) j[p.name] = p.on; if (g_updater) j["update"] = g_updater->automatic.load(); j["key"] = g_key; j["mods"] = g_mods; j["version"] = VERSION; std::ofstream(g_home / "config" / "client.json", std::ios::binary) << j.dump(2); }

// ---- The window ----
static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_target = nullptr;
static UINT g_w = 0, g_h = 0;

static void Target(UINT w, UINT h) {
    if (g_target) { g_target->Release(); g_target = nullptr; }
    if (w && h) { g_swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0); g_w = w; g_h = h; }
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back)))) { g_device->CreateRenderTargetView(back, nullptr, &g_target); back->Release(); }
}
static bool MakeDevice() {
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1; d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.OutputWindow = g_window; d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    for (const D3D_DRIVER_TYPE type : { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP })
        if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, type, nullptr, 0, want, 2, D3D11_SDK_VERSION, &d, &g_swap, &g_device, nullptr, &g_context))) { Target(0, 0); return true; }
    return false;
}
static bool Layer() { return std::any_of(g_layer.begin(), g_layer.end(), [](const auto& p) { return p.second; }); }
static void SetClicks(bool on, bool layer) {   // every click beside what is drawn goes to the game; one on a plugin's window with the menu closed leaves the game in front
    const LONG_PTR style = GetWindowLongPtrW(g_window, GWL_EXSTYLE), none = WS_EX_TRANSPARENT | WS_EX_NOACTIVATE, want = (style & ~none) | (on ? 0 : layer ? WS_EX_NOACTIVATE : none);
    if (style != want) SetWindowLongPtrW(g_window, GWL_EXSTYLE, want);
}
static void Tray(DWORD what) {
    NOTIFYICONDATAW n{ sizeof(n) };
    n.hWnd = g_window; n.uID = 1; n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; n.uCallbackMessage = kTray; n.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    wcscpy_s(n.szTip, L"Market Pricer");
    Shell_NotifyIconW(what, &n);
}
static void Notify(const std::string& title, const std::string& text) {   // Windows' own notification
    NOTIFYICONDATAW n{ sizeof(n) };
    n.hWnd = g_window; n.uID = 1; n.uFlags = NIF_INFO; n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON; n.hBalloonIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    wcsncpy_s(n.szInfoTitle, fs::path(title).c_str(), _TRUNCATE); wcsncpy_s(n.szInfo, fs::path(text).c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
static void UpdateNow() { g_updateNow = true; if (!g_updater->Get().ready) g_updater->Download(); }
static void OnClipboard() {
    if (!g_gameWindow || GetForegroundWindow() != g_gameWindow || !OpenClipboard(g_window)) return;
    std::string text;
    if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) { text = Memory::Utf8(p); GlobalUnlock(h); }
    CloseClipboard();
    POINT at; GetCursorPos(&at); ScreenToClient(g_gameWindow, &at);
    g_game.Copied(text, static_cast<float>(at.x), static_cast<float>(at.y));
}
static LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (g_pick && (m == WM_KEYDOWN || m == WM_SYSKEYDOWN)) {
        const UINT key = static_cast<UINT>(a);
        if (key == VK_SHIFT || key == VK_CONTROL || key == VK_MENU || key == VK_LWIN || key == VK_RWIN) return 0;
        if (key == VK_ESCAPE) { g_pick = false; return 0; }
        const UINT mods = (GetKeyState(VK_CONTROL) < 0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU) < 0 ? MOD_ALT : 0) | (GetKeyState(VK_SHIFT) < 0 ? MOD_SHIFT : 0);
        g_pickBad = MapVirtualKeyW(key, MAPVK_VK_TO_CHAR) && !(mods & (MOD_CONTROL | MOD_ALT));   // a letter would be missing in the chat
        if (!g_pickBad) { g_key = key; g_mods = mods; g_pick = false; SaveChoices(); }
        return 0;
    }
    if ((g_menu || Layer()) && ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(w, m, a, b)) return 1;
    switch (m) {
    case WM_HOTKEY: g_menu = !g_menu; return 0;
    case WM_CLIPBOARDUPDATE: OnClipboard(); return 0;
    case kTray:
        if (LOWORD(b) == NIN_BALLOONUSERCLICK) { if (!g_updater->Get().found.empty()) UpdateNow(); else g_menu = g_raise = true; }
        // The click itself brings the taskbar to the front, which has just hidden the window.
        if (LOWORD(b) == WM_LBUTTONUP) { if (g_menu && (g_shown || GetTickCount64() - g_left < 700)) g_menu = false; else g_menu = g_raise = true; }
        if (LOWORD(b) == WM_RBUTTONUP) {
            const HMENU menu = CreatePopupMenu(); POINT p; GetCursorPos(&p);
            AppendMenuW(menu, 0, 1, L"Settings"); AppendMenuW(menu, 0, 2, L"Exit");
            SetForegroundWindow(w);
            const int picked = TrackPopupMenu(menu, TPM_RETURNCMD, p.x, p.y, 0, w, nullptr);
            DestroyMenu(menu);
            if (picked == 1) g_menu = g_raise = true;
            if (picked == 2) g_quit = true;
        }
        return 0;
    case WM_SYSCOMMAND: if ((a & 0xFFF0) == SC_KEYMENU) return 0; break;
    case WM_CLOSE: case WM_ENDSESSION: g_quit = true; return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

// ---- The game's process ----
extern "C" __declspec(dllexport) void Host_Ritual(int* tribute, int* left) { const auto r = g_game.RitualNow(); *tribute = r.tribute; *left = r.left; }   // asked by the farm counter; -1: not shown
static HWND WindowOf(DWORD pid) {
    struct Want { DWORD pid; HWND found; } want{ pid, nullptr };
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        auto& want = *reinterpret_cast<Want*>(p); DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
        wchar_t title[64]{}; GetWindowTextW(w, title, 64);
        if (pid != want.pid || std::wstring_view(title) != L"Path of Exile 2" || (g_testGame.empty() && !IsWindowVisible(w))) return TRUE;
        want.found = w; return FALSE;
    }, reinterpret_cast<LPARAM>(&want));
    return want.found;
}
static void FindGame() {
    const auto s = g_game.Now();
    if (s && s->mem.Alive() && IsWindow(g_gameWindow)) return;
    if (s) { g_game.Detach(); g_gameWindow = nullptr; Log("info", "the game closed"); }
    static ULONGLONG next = 0; static DWORD failed = 0;
    if (GetTickCount64() < next) return;
    next = GetTickCount64() + 2000;
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W p{ sizeof(p) }; DWORD pid = 0;
    if (all != INVALID_HANDLE_VALUE) {
        for (BOOL more = Process32FirstW(all, &p); more && !pid; more = Process32NextW(all, &p))
            if (g_testGame.empty() ? std::any_of(std::begin(kGames), std::end(kGames), [&](const wchar_t* n) { return !_wcsicmp(n, p.szExeFile); }) : !_wcsicmp(g_testGame.c_str(), p.szExeFile)) pid = p.th32ProcessID;
        CloseHandle(all);
    }
    if (!pid) { failed = 0; g_game.Detach(); return; }
    const HWND window = WindowOf(pid);
    if (!window || failed == pid) return;   // still starting, or known not to work
    g_gameWindow = window;
    if (g_game.Attach(pid)) {
        const auto now = g_game.Now();
        Log("info", "game found" + std::string(now->counter ? "" : ", area counter not found") + (now->cull ? "" : ", cull not found"));
    } else { failed = pid; g_gameWindow = nullptr; Log("error", g_game.Problem()); }
}

// ---- The window's pages ----
static std::string Ago(std::time_t at) {
    const long long m = (std::max)(0LL, static_cast<long long>(std::time(nullptr) - at) / 60);
    return m < 1 ? "just now" : m < 60 ? std::to_string(m) + " min ago" : std::to_string(m / 60) + " h ago";
}
static void DrawHome() {
    const auto st = g_prices->Get(); const auto seen = g_game.Look(); const std::string problem = g_game.Problem();
    const float half = (ImGui::GetContentRegionAvail().x - 12) / 2;
    Look::Card("game", Look::kGame, "Game", half);
    if (!problem.empty()) { ImGui::PushStyleColor(ImGuiCol_Text, Look::kBad); ImGui::TextWrapped("%s", problem.c_str()); ImGui::PopStyleColor(); }
    else ImGui::TextColored(g_frame.attached ? Look::kGood : Look::kDim, g_frame.attached ? "Connected" : "Waiting for Path of Exile 2");
    if (g_frame.inGame) {
        size_t items = 0; for (const Grid& g : seen->grids) items += g.tiles.size();
        ImGui::TextDisabled("%zu items on screen, %zu on the ground", items, seen->drops.size());
        ImGui::TextDisabled("Area level %d", g_frame.level);
    } else { ImGui::TextDisabled("%s", g_frame.attached ? "Not in an area" : "Start the game in English,"); ImGui::TextDisabled("%s", g_frame.attached ? "" : "windowed or windowed fullscreen"); }
    Look::EndCard();
    ImGui::SameLine(0, 12);
    Look::Card("list", Look::kPrices, "Price list", half);
    if (!st.problem.empty()) { ImGui::PushStyleColor(ImGuiCol_Text, Look::kBad); ImGui::TextWrapped("%s", st.problem.c_str()); ImGui::PopStyleColor(); }
    else ImGui::TextColored(st.count && !st.busy ? Look::kGood : Look::kDim, st.busy ? "Loading ..." : st.count ? "Up to date" : "No prices yet");
    ImGui::TextDisabled("%zu prices from poe.ninja%s%s", st.count, st.count ? ", " : "", st.count ? Ago(st.at).c_str() : "");
    ImGui::TextDisabled("%s", st.league.empty() ? " " : st.league.c_str());
    ImGui::SetCursorPos({ half - 46, 12 }); ImGui::BeginDisabled(st.busy); if (ImGui::Button(Look::kAgain, { 32, 28 })) g_prices->Refresh(); ImGui::EndDisabled(); ImGui::SetItemTooltip("Load the prices again");
    Look::EndCard();
    ImGui::Dummy({ 0, 2 });

    static constexpr const char* names[] = { "Item level", "Required level", "Corrupted", "Mirrored" };
    int known = 0; for (int i = 0; i < Learner::Count; ++i) known += g_game.learner.Known(static_cast<Learner::Field>(i)).has_value();
    Look::Card("learn", Look::kLearn, "Teach it your items");
    ImGui::SameLine(); ImGui::TextDisabled("%d of %d", known, static_cast<int>(Learner::Count));
    ImGui::PushStyleColor(ImGuiCol_Text, Look::kDim);
    ImGui::TextWrapped("It learns these by itself from the items you price check or search first with the mouse. To be quicker, hover items and press Ctrl+C on each: at least six, two of them corrupted, with different item levels. "
                       "Until then white items are not searched, and other items are searched without their item level.");
    ImGui::PopStyleColor();
    if (ImGui::BeginTable("fields", 2)) {
        for (int i = 0; i < Learner::Count; ++i) {
            const auto f = static_cast<Learner::Field>(i); const bool is = g_game.learner.Known(f).has_value();
            ImGui::TableNextColumn();
            ImGui::TextColored(is ? Look::kGood : Look::kDim, "%s", is ? Look::kCheck : Look::kWait); ImGui::SameLine(); ImGui::TextUnformatted(names[i]);
            if (!is) { ImGui::SameLine(); ImGui::TextDisabled("%d copied", g_game.learner.Samples(f)); }
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("Start over")) g_game.learner.Forget();
    ImGui::SetItemTooltip("Forget these and learn them again, after a game patch for example");
    Look::EndCard();
    ImGui::Dummy({ 0, 2 });
    const auto up = g_updater->Get();
    Look::Card("update", Look::kGet, "Updates", half);
    if (!up.problem.empty()) ImGui::TextColored(Look::kBad, "%s", up.problem.c_str());
    else if (up.ready) ImGui::TextColored(Look::kGold, "Version %s is ready", up.found.c_str());
    else if (!up.found.empty()) ImGui::TextColored(Look::kGold, up.busy ? "Downloading version %s ..." : "Version %s is available", up.found.c_str());
    else ImGui::TextColored(up.checked && !up.busy ? Look::kGood : Look::kDim, up.busy || !up.checked ? "Checking ..." : "Up to date");
    if (up.ready) { if (Look::GoldButton("Restart and update")) UpdateNow(); }
    else if (!up.found.empty() && !up.busy) { if (Look::GoldButton("Update")) UpdateNow(); }
    else ImGui::TextDisabled("This is version %s", kVersion);
    bool automatic = g_updater->automatic;
    if (Look::Switch("automatic", &automatic)) { g_updater->automatic = automatic; SaveChoices(); if (automatic) g_updater->Check(); }
    ImGui::SameLine(); ImGui::TextDisabled("Update automatically");
    ImGui::SetCursorPos({ half - 46, 12 }); ImGui::BeginDisabled(up.busy); if (ImGui::Button(Look::kAgain, { 32, 28 })) g_updater->Check(); ImGui::EndDisabled(); ImGui::SetItemTooltip("Look for a new version now");
    Look::EndCard();
    ImGui::SameLine(0, 12);
    Look::Card("keys", Look::kKeys, "Shortcut", half);
    if (g_pick) ImGui::TextColored(g_pickBad ? Look::kBad : Look::kGold, "%s", g_pickBad ? "Add Ctrl or Alt to a key that types" : "Press the new key (Esc: keep the old)");
    else if (g_keyTaken) ImGui::TextColored(Look::kBad, "%s is taken by another program", KeyName().c_str());
    else ImGui::TextColored(Look::kGold, "%s", KeyName().c_str());
    if (!g_pick) { ImGui::SameLine(); ImGui::SetCursorPosX(half - 86); if (ImGui::Button("Change", { 70, 0 })) { g_pick = true; g_pickBad = false; } }
    ImGui::TextDisabled("Opens this window and sends it to the tray,"); ImGui::TextDisabled("in the game and in here.");
    Look::EndCard();
}
static void DrawMenu(bool overGame) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (overGame) {
        ImGui::SetNextWindowSize({ (std::min)(size.x, 1000.0f), (std::min)(size.y, 640.0f) }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos({ size.x / 2, size.y / 2 }, ImGuiCond_FirstUseEver, { .5f, .5f });
        ImGui::SetNextWindowSizeConstraints({ (std::min)(size.x, 640.0f), (std::min)(size.y, 420.0f) }, size);
    } else { ImGui::SetNextWindowSize(size); ImGui::SetNextWindowPos({ 0, 0 }); }
    static int page = 0; if (g_testTab >= 0) page = g_testTab == 2 && !g_plugins[1].here ? 0 : g_testTab;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });
    const bool draw = ImGui::Begin(overGame ? "###menu" : "###program", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | (overGame ? 0 : ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings));
    ImGui::PopStyleVar();
    if (draw) {
        const ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize(); constexpr float side = 196;
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled({ p.x + 1, p.y + 1 }, { p.x + side, p.y + z.y - 1 }, ImGui::GetColorU32(Look::kSide), 11, ImDrawFlags_RoundCornersLeft);
        d->AddLine({ p.x + side, p.y + 1 }, { p.x + side, p.y + z.y - 1 }, ImGui::GetColorU32(Look::kLine));
        ImGui::SetCursorPos({ 12, 16 });
        ImGui::BeginChild("side", { side - 24, z.y - 28 }, 0, ImGuiWindowFlags_NoScrollbar);
        if (Look::logo) { const ImVec2 at = ImGui::GetCursorScreenPos(); ImGui::GetWindowDrawList()->AddImage(Look::logo, { at.x + 2, at.y }, { at.x + 34, at.y + 32 }); }
        ImGui::SetCursorPos({ 44, 6 }); Look::Big("Market Pricer", 18);
        ImGui::SetCursorPosY(54); ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{ 0, 4 });
        if (Look::Nav(Look::kHome, "Overview", page == 0, false)) page = 0;
        if (Look::Nav(Look::kPrices, "Prices", page == 1, !g_plugins[0].on)) page = 1;
        if (g_plugins[1].here) if (Look::Nav(Look::kFarm, "Farm Counter", page == 2, !g_plugins[1].on)) page = 2;
        ImGui::PopStyleVar();
        const bool bad = !g_game.Problem().empty();
        if (const auto up = g_updater->Get(); !up.found.empty()) {   // on every page
            ImGui::SetCursorPos({ 4, z.y - 28 - 106 }); ImGui::BeginDisabled(up.busy || g_updateNow);
            const std::string text = up.busy || g_updateNow ? "Updating ..." : "Update to " + up.found;
            ImGui::PushStyleColor(ImGuiCol_Button, Look::Fade(Look::kGold, .85f)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Look::kGold); ImGui::PushStyleColor(ImGuiCol_Text, Look::kSide);
            if (ImGui::Button(text.c_str(), { side - 32, 34 })) UpdateNow();
            ImGui::PopStyleColor(3); ImGui::EndDisabled();
        }
        ImGui::SetCursorPos({ 4, z.y - 28 - 62 });
        if (ImGui::InvisibleButton("exit", { side - 32, 28 })) g_quit = true;
        { const ImVec2 at = ImGui::GetItemRectMin(); const ImU32 col = ImGui::GetColorU32(ImGui::IsItemHovered() ? Look::kBad : Look::kDim); ImDrawList* e = ImGui::GetWindowDrawList(); e->AddText({ at.x + 11, at.y + 5 }, col, Look::kExit); e->AddText({ at.x + 41, at.y + 5 }, col, "Exit"); }
        ImGui::SetCursorPos({ 15, z.y - 28 - 26 });
        ImGui::PushFont(nullptr, 14); ImGui::TextColored(bad ? Look::kBad : g_frame.attached ? Look::kGood : Look::kDim, "%s", bad ? "Game not readable" : g_frame.attached ? "Game connected" : "No game yet");
        ImGui::SameLine(side - 24 - ImGui::CalcTextSize(kVersion).x - 2); ImGui::TextDisabled("%s", kVersion); ImGui::PopFont();
        ImGui::EndChild();

        Plugin* const part = page ? &g_plugins[page - 1] : nullptr;
        ImGui::SetCursorPos({ side + 22, 18 }); Look::Big(page == 0 ? "Overview" : page == 1 ? "Prices" : "Farm Counter", 24);
        if (part && part->it) { ImGui::SameLine(0, 16); ImGui::SetCursorPosY(23); bool on = part->on; if (Look::Switch("on", &on)) { part->Switch(on); SaveChoices(); } ImGui::SetItemTooltip(on ? "Turn off" : "Turn on"); }
        ImGui::SetCursorPos({ z.x - 46, 16 });
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{}); if (ImGui::Button(Look::kClose, { 32, 32 })) g_menu = false; ImGui::PopStyleColor(); ImGui::SetItemTooltip("Close (%s). It keeps running next to the clock.", KeyName().c_str());
        ImGui::SetCursorPos({ side + 22, 64 });
        if (ImGui::BeginChild("page", { z.x - side - 36, z.y - 64 - 14 })) {
            if (!part) DrawHome();
            else if (!part->it) ImGui::TextWrapped("%s", part->problem.c_str());
            else if (!part->on) ImGui::TextDisabled("This is turned off. Use the switch above to turn it on.");
            else { ImGui::PushID(part->name.c_str()); part->Bind(); g_drawing = part->name; const Look::Tight tight(page == 2); part->it->DrawSettings(); ImGui::PopID(); }
        }
        ImGui::EndChild();
        // Without the game the page fills the program's own window: its top moves that.
        if (!overGame && g_testGame.empty() && ImGui::IsMouseClicked(0) && ImGui::GetMousePos().y < 60 && !ImGui::IsAnyItemHovered()) g_drag = true;
    }
    ImGui::End();
}
// Over the game, for a while: Windows holds its own notifications back while a game is in front.
static void DrawNotice() {
    const auto up = g_updater->Get();
    if (up.found.empty()) return;
    ImGui::SetNextWindowPos({ ImGui::GetIO().DisplaySize.x / 2, 24 }, ImGuiCond_Always, { .5f, 0 });
    if (ImGui::Begin("###notice", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::TextColored(Look::kGold, "%s", Look::kGet); ImGui::SameLine(); Look::Big(("Market Pricer " + up.found + " is available").c_str(), 17);
        ImGui::TextDisabled("Press %s to open it and update", KeyName().c_str());
    }
    ImGui::End();
}
// The league picked in the plugin's Market tab; "" for the current one.
static std::string LeagueSetting() {
    std::ifstream f(g_home / "Plugins" / "MarketPricer" / "config" / "settings.json", std::ios::binary);
    const auto j = nlohmann::json::parse(f, nullptr, false);
    if (!j.is_object() || !j.contains("market") || !j["market"].is_object()) return {};
    return j["market"].value("league", std::string());
}
static void SavePicture(const std::wstring& file) {
    ID3D11Texture2D *back = nullptr, *copy = nullptr;
    if (FAILED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
    D3D11_TEXTURE2D_DESC d; back->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    g_device->CreateTexture2D(&d, nullptr, &copy); g_context->CopyResource(copy, back);
    D3D11_MAPPED_SUBRESOURCE map{};
    if (SUCCEEDED(g_context->Map(copy, 0, D3D11_MAP_READ, 0, &map))) {
        std::ofstream f(fs::path(file), std::ios::binary); f << "P6\n" << d.Width << " " << d.Height << "\n255\n";
        for (UINT y = 0; y < d.Height; ++y) for (UINT x = 0; x < d.Width; ++x) f.write(static_cast<const char*>(map.pData) + y * map.RowPitch + x * 4, 3);
        g_context->Unmap(copy, 0);
    }
    copy->Release(); back->Release();
}

// Puts what the program carries inside itself into its own folder; what is there already stays.
static bool Unpack(const fs::path& to) {
    const HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(1), RT_RCDATA); const HGLOBAL h = r ? LoadResource(nullptr, r) : nullptr;
    const char* at = h ? static_cast<const char*>(LockResource(h)) : nullptr;
    if (!at) return false;
    const auto number = [&] { uint32_t n; std::memcpy(&n, at, 4); at += 4; return n; };
    for (uint32_t left = number(); left; --left) {
        const uint32_t name = number(), size = number();
        const fs::path file = to / std::string(at, name); const std::string_view data(at + name, size); at += name + size;
        std::error_code ec;
        if (fs::file_size(file, ec) == size && !ec) { std::ifstream f(file, std::ios::binary); std::string old(size, 0); if (f.read(old.data(), size) && old == data) continue; }
        fs::create_directories(file.parent_path(), ec);
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        if (!f.write(data.data(), size) || !f.flush()) return false;
    }
    return true;
}
static ImTextureID Picture(HICON icon, int n) {
    BITMAPINFO b{}; b.bmiHeader = { sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB };
    void* bits = nullptr; const HDC dc = CreateCompatibleDC(nullptr); const HBITMAP map = CreateDIBSection(dc, &b, DIB_RGB_COLORS, &bits, nullptr, 0);
    ID3D11ShaderResourceView* view = nullptr;
    if (map && icon) {
        const HGDIOBJ old = SelectObject(dc, map); DrawIconEx(dc, 0, 0, icon, n, n, 0, nullptr, DI_NORMAL); GdiFlush();
        D3D11_TEXTURE2D_DESC d{}; d.Width = d.Height = n; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA data{ bits, static_cast<UINT>(n * 4), 0 }; ID3D11Texture2D* t = nullptr;
        if (SUCCEEDED(g_device->CreateTexture2D(&d, &data, &t))) { g_device->CreateShaderResourceView(t, nullptr, &view); t->Release(); }
        SelectObject(dc, old);
    }
    DeleteObject(map); DeleteDC(dc); if (icon) DestroyIcon(icon);
    return reinterpret_cast<ImTextureID>(view);
}

// Another copy of the program runs: it is asked to close, and this one takes its place. Not when it is this very file, or when a newer version was here.
static bool TakeOver(const fs::path& self, const wchar_t* kind) {
    const HWND window = FindWindowW(kind, nullptr); DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid)) return false;
    std::ifstream f(g_home / "config" / "client.json", std::ios::binary);
    const auto j = nlohmann::json::parse(f, nullptr, false);
    if (j.is_object() && Online::Number(j.value("version", std::string())) > Online::Number(VERSION)) return false;
    const HANDLE other = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!other) return false;
    wchar_t file[1024]{}; DWORD n = 1024; std::error_code ec;
    const bool gone = QueryFullProcessImageNameW(other, 0, file, &n) && !fs::equivalent(file, self, ec) && PostMessageW(window, WM_CLOSE, 0, 0) && WaitForSingleObject(other, 15000) == WAIT_OBJECT_0;
    CloseHandle(other);
    return gone;
}

// A file seen as memory, as long as the program runs: only what is looked at is read, big fonts cost next to nothing.
static std::pair<void*, int> MapFile(const fs::path& p) {
    const HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr); if (f == INVALID_HANDLE_VALUE) return {}; LARGE_INTEGER n{}; void* at = nullptr;
    if (GetFileSizeEx(f, &n) && n.QuadPart > 1000 && n.QuadPart < 200000000) if (const HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr)) { at = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0); CloseHandle(m); }
    CloseHandle(f); return { at, at ? static_cast<int>(n.QuadPart) : 0 };
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0; wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring picture; ULONGLONG length = 0;
    const bool trial = argc == 3 && !wcscmp(argv[1], L"--window");   // <process>: a real window, over a stand-in for the game
    if (trial) { g_testGame = argv[2]; g_trial = true; }
    if (argc == 5 && !wcscmp(argv[1], L"--test")) { g_testGame = argv[2]; picture = argv[3]; length = wcstoull(argv[4], nullptr, 10) * 1000; }   // <process> <picture> <seconds>: nothing shows on the screen
    const bool test = !g_testGame.empty() && !trial;
    if (test || trial) SetEnvironmentVariableA("MARKET_NO_COPY", "1");   // no keys to the real game
    HANDLE only = nullptr;
    wchar_t own[1024]{}; GetModuleFileNameW(nullptr, own, 1024); const fs::path self(own), beside = self.parent_path();
    if (test || trial) g_home = beside / "home";
    else { wchar_t* local = nullptr; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) g_home = fs::path(local) / "Market Pricer"; CoTaskMemFree(local); if (g_home.empty()) g_home = beside / "Market Pricer data"; }
    const wchar_t* const kind = test ? L"MarketPricerTest" : trial ? L"MarketPricerTrial" : L"MarketPricerClient";   // a test never meets the program in use
    if (!test) for (int turn = 0; only = CreateMutexW(nullptr, TRUE, (std::wstring(L"Local\\") + kind).c_str()), GetLastError() == ERROR_ALREADY_EXISTS; ++turn) {
        if (only) CloseHandle(only);
        if (!turn && TakeOver(self, kind)) continue;
        if (!trial) MessageBoxW(nullptr, L"Market Pricer is already running. Its icon is next to the clock.\n\nTo start this copy instead, right-click that icon, choose Exit and start this one again.", L"Market Pricer", MB_OK);
        return trial ? 2 : 0;
    }
    std::error_code ec;
    if (!fs::exists(g_home / "config", ec) && fs::exists(beside / "Plugins" / "MarketPricer", ec)) {   // started where 0.1.0 was: its settings and history come along
        fs::create_directories(g_home, ec);
        for (const char* part : { "Plugins", "config" }) fs::copy(beside / part, g_home / part, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
    }
    { fs::path old = self; old += L".old"; for (int i = 0; i < 20 && fs::exists(old, ec) && !fs::remove(old, ec); ++i) Sleep(100); }   // the version before an update
    if (!Unpack(g_home)) { MessageBoxW(nullptr, (L"Market Pricer could not write its files to\n" + g_home.wstring()).c_str(), L"Market Pricer", MB_ICONERROR); return 1; }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    g_game.o.Load(g_home / "data" / "offsets.txt");
    g_game.texts.Load(g_home / "data");
    g_game.runes.Load(g_home / "data" / "runeshapes.txt");
    SetCurrentDirectoryW(g_home.c_str());   // the pictures of the runes are asked for from here
    g_game.learner.Load(g_home / "config" / "learned.txt");
    if (!g_game.o["ingame_ui"] || !g_game.texts.Mods()) { MessageBoxW(nullptr, L"This copy of Market Pricer is damaged. Please get it again.", L"Market Pricer", MB_ICONERROR); return 1; }

    WNDCLASSEXW c{ sizeof(c) }; c.lpfnWndProc = Proc; c.hInstance = instance; c.hCursor = LoadCursorW(nullptr, IDC_ARROW); c.lpszClassName = kind; c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    RegisterClassExW(&c);
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW, c.lpszClassName, L"Market Pricer", WS_POPUP, (sw - 1010) / 2, (sh - 680) / 2, 1010, 680, nullptr, nullptr, instance, nullptr);
    if (!g_window) return 1;
    SetLayeredWindowAttributes(g_window, 0, 255, LWA_ALPHA);
    const MARGINS glass{ -1, -1, -1, -1 }; DwmExtendFrameIntoClientArea(g_window, &glass);
    if (!MakeDevice()) { MessageBoxW(nullptr, L"Direct3D 11 could not be started.", L"Market Pricer", MB_ICONERROR); return 1; }
    if (!test) {
        Tray(NIM_ADD);
        AddClipboardFormatListener(g_window);
    }
    IMGUI_CHECKVERSION(); ImGui::CreateContext(); Look::Apply();
    ImGuiIO& io = ImGui::GetIO();
    const std::string ini = [] { const auto u = (g_home / "config" / "window.ini").u8string(); return std::string(u.begin(), u.end()); }();
    fs::create_directories(g_home / "config", ec);
    io.IniFilename = test ? nullptr : ini.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    wchar_t windows[MAX_PATH]{}; GetWindowsDirectoryW(windows, MAX_PATH);
    if (const fs::path font = fs::path(windows) / "Fonts" / "segoeui.ttf"; fs::exists(font, ec)) {
        static constexpr ImWchar tilde[] = { '~', '~', 0 }, others[] = { 1, '~' - 1, '~' + 1, 0xFFFF, 0 };
        const fs::path thick = fs::path(windows) / "Fonts" / "segoeuib.ttf";
        ImFontConfig text; if (fs::exists(thick, ec)) text.GlyphExcludeRanges = tilde;
        io.Fonts->AddFontFromFileTTF(font.string().c_str(), 18.0f, &text);
        if (text.GlyphExcludeRanges) {   // "about": as small as prices are, the font's own looks like a dash
            ImFontConfig how; how.MergeMode = true; how.GlyphExcludeRanges = others; how.GlyphOffset.y = -1;
            io.Fonts->AddFontFromFileTTF(thick.string().c_str(), 26.0f, &how);
        }
    } else io.Fonts->AddFontDefault();
    static std::string icons;   // Font Awesome 6, which the plugins draw their signs with
    if (std::ifstream f(g_home / "data" / "icons.ttf", std::ios::binary); f) {
        icons.assign(std::istreambuf_iterator<char>(f), {});
        ImFontConfig how; how.MergeMode = true; how.FontDataOwnedByAtlas = false; how.PixelSnapH = true; how.GlyphMinAdvanceX = 18; how.GlyphOffset.y = 1;
        io.Fonts->AddFontFromMemoryTTF(icons.data(), static_cast<int>(icons.size()), 15.0f, &how);
    }
    std::vector<std::pair<void*, int>> more; for (const wchar_t* f : { L"msyh.ttc", L"malgun.ttf", L"msjh.ttc", L"YuGothM.ttc", L"msgothic.ttc", L"LeelawUI.ttf" }) if (const auto m = MapFile(fs::path(windows) / "Fonts" / f); m.first) more.push_back(m);
    const auto letters = [&] { for (const auto& m : more) { ImFontConfig c; c.MergeMode = true; c.FontDataOwnedByAtlas = false; io.Fonts->AddFontFromMemoryTTF(m.first, m.second, 18.0f, &c); } };   // Chinese, Korean, Japanese, Thai: whatever the fonts before do not have
    letters();
    if (const fs::path font = fs::path(windows) / "Fonts" / "seguisb.ttf"; fs::exists(font, ec)) { Look::bold = io.Fonts->AddFontFromFileTTF(font.string().c_str(), 18.0f); letters(); }
    Look::logo = Picture(static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, 0)), 32);
    ImGui_ImplWin32_Init(g_window); ImGui_ImplDX11_Init(g_device, g_context);

    {   // The weights of runes are set in Fixer's radar, which is not here: without them only zeros would show.
        const fs::path file = g_home / "Plugins" / "MarketPricer" / "config" / "settings.json";
        std::ifstream f(file, std::ios::binary); auto j = f ? nlohmann::json::parse(f, nullptr, false) : nlohmann::json::object(); f.close();
        if (j.is_object() && j.value("showRuneshapeWeights", true)) { j["showRuneshapeWeights"] = false; fs::create_directories(file.parent_path(), ec); std::ofstream(file, std::ios::binary) << j.dump(2); }
    }
    g_prices = std::make_unique<Prices>(g_home / "config" / "poe_ninja.json");
    g_prices->SetLeague(LeagueSetting());
    {
        std::ifstream f(g_home / "config" / "client.json", std::ios::binary);
        const auto j = nlohmann::json::parse(f, nullptr, false);
        if (j.is_object()) for (Plugin& p : g_plugins) p.on = j.value(p.name, true);
        for (Plugin& p : g_plugins) {
            const fs::path folder = g_home / "Plugins" / p.name;
            p.here = fs::exists(folder / (p.name + ".dll"), ec);   // Farm Counter is not in every copy of the program
            if (p.here && !p.Load(folder, g_device)) Log("error", p.problem);
        }
        g_updater = std::make_unique<Online::Updater>(g_home / "update", j.is_object() ? j.value("update", true) : true);
        if (j.is_object()) {
            if (const UINT key = j.value("key", 0u); key > 0 && key < 255) { g_key = key; g_mods = j.value("mods", 0u) & (MOD_ALT | MOD_CONTROL | MOD_SHIFT); }
            if (const std::string before = j.value("version", std::string()); !test && !before.empty() && Online::Number(before) < Online::Number(VERSION)) Notify("Market Pricer was updated", std::string("This is version ") + VERSION + " now.");
        }
        SaveChoices();
    }
    const HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread worker([&] { while (WaitForSingleObject(stop, 120) == WAIT_TIMEOUT) try { g_game.Scan(); } catch (const std::exception& e) { Log("error", e.what()); } });

    const ULONGLONG start = GetTickCount64(); ULONGLONG saved = start; int frames = 0; bool menuWas = false; RECT placed{};
    for (; !g_quit;) {
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) { TranslateMessage(&m); DispatchMessageW(&m); if (m.message == WM_QUIT) g_quit = true; }
        if (test) g_menu = GetTickCount64() - start > length / 2;
        FindGame();
        // A new version goes in place while no game runs, or when asked to.
        if (static ULONGLONG look = 0; GetTickCount64() > look) { look = GetTickCount64() + 1000; if (g_updater->automatic && !g_gameWindow && g_updater->Get().ready && !g_updater->Tried()) g_restart = true; }
        if (g_updateNow) {
            const auto up = g_updater->Get();
            if (up.ready) { g_restart = true; g_updateNow = false; } else if (!up.busy && !up.problem.empty()) g_updateNow = false;
        }
        // Told once of each version: by Windows, and over the game. Without a game an automatic update needs no word before.
        if (static std::string told; !g_restart) if (const auto up = g_updater->Get(); !up.found.empty() && !up.busy && told != up.found) {
            told = up.found; g_noticeUntil = GetTickCount64() + 20000;
            if (!test) Notify("Market Pricer " + up.found + " is available", "Click here to restart and update.");
        }
        if (static std::string said; g_updater->Get().problem != said) { said = g_updater->Get().problem; if (!said.empty()) Log("error", "update: " + said); }
        if (g_restart) {
            g_updater->Try();
            if (Online::Replace(self, g_updater->File())) { Log("info", "updating to " + g_updater->Get().found); break; }
            g_restart = false; Log("error", "the new version could not be put in place");
            if (!test) MessageBoxW(g_window, (L"The new version could not be put in this folder. It is here:\n" + g_updater->File().wstring()).c_str(), L"Market Pricer", MB_OK);
        }
        // Over the game's picture, or in the middle of the screen while there is no game.
        RECT r{}; POINT zero{};
        const bool game = g_gameWindow && GetClientRect(g_gameWindow, &r) && r.right > 0 && !IsIconic(g_gameWindow);
        if (game) { if (!test) ClientToScreen(g_gameWindow, &zero); OffsetRect(&r, zero.x, zero.y); } else r = { (sw - 1010) / 2, (sh - 680) / 2, (sw + 1010) / 2, (sh + 680) / 2 };
        if (!EqualRect(&r, &placed)) { SetWindowPos(g_window, game ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE); placed = r; Target(static_cast<UINT>(r.right - r.left), static_cast<UINT>(r.bottom - r.top)); }
        // Without the game an ordinary window with its place in the taskbar, over the game a layer on top of it.
        if (static int over = -1; !test && over != static_cast<int>(game)) {
            over = game; ShowWindow(g_window, SW_HIDE); g_shown = false; menuWas = false;
            const LONG_PTR style = GetWindowLongPtrW(g_window, GWL_EXSTYLE);
            SetWindowLongPtrW(g_window, GWL_EXSTYLE, game ? (style | WS_EX_TOOLWINDOW) & ~static_cast<LONG_PTR>(WS_EX_APPWINDOW) : (style | WS_EX_APPWINDOW) & ~static_cast<LONG_PTR>(WS_EX_TOOLWINDOW));
            SetWindowPos(g_window, game ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        HWND front = Front();
        if (g_raise && !test) {
            if (game && front != g_gameWindow) SetForegroundWindow(g_gameWindow);
            ShowWindow(g_window, SW_SHOWNOACTIVATE); SetForegroundWindow(g_window); g_shown = true; front = Front();
        }
        g_raise = false;
        // Over the game only while the game or this program is in front: another one must not be covered.
        DWORD owner = 0; if (front) GetWindowThreadProcessId(front, &owner);
        const bool ours = owner == GetCurrentProcessId(), want = !game ? g_menu : !front ? g_shown : front == g_gameWindow || ours;
        if (!test && want != g_shown) { ShowWindow(g_window, want ? SW_SHOWNOACTIVATE : SW_HIDE); g_shown = want; if (!want) g_left = GetTickCount64(); }
        if (!g_menu || (!ours && front)) g_pick = false;
        if (static ULONGLONG again = 0; !test) {
            static UINT key = 0, mods = 0;   // what is taken now
            const bool take = !g_pick && (ours || (game && front == g_gameWindow));
            if (key && (!take || key != g_key || mods != g_mods)) { UnregisterHotKey(g_window, kHotkey); key = 0; again = 0; }
            if (take && !key && GetTickCount64() >= again) { if (RegisterHotKey(g_window, kHotkey, g_mods | MOD_NOREPEAT, g_key)) { key = g_key; mods = g_mods; } else again = GetTickCount64() + 2000; g_keyTaken = !key; }
        }
        const bool layer = game && !g_menu && Layer();
        if (menuWas && !g_menu) { if (!test && g_gameWindow && front == g_window) SetForegroundWindow(g_gameWindow); for (const Plugin& p : g_plugins) p.Save(); g_prices->SetLeague(LeagueSetting()); }
        if (!menuWas && g_menu && !test && want) SetForegroundWindow(g_window);
        menuWas = g_menu;
        g_frame = g_game.Update(static_cast<float>(g_w), static_cast<float>(g_h));
        g_places.known.clear();
        if (GetTickCount64() - saved > 60000) { saved = GetTickCount64(); for (const Plugin& p : g_plugins) p.Save(); g_prices->SetLeague(LeagueSetting()); }
        if (!want && !test && !g_frame.attached) { Sleep(100); continue; }   // with the game in the background the farm counter goes on

        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame();
        if (game && !test) {   // the game has the mouse unless it is over something drawn: where it is, for the menu and the plugins' windows
            POINT at{}; bool here = GetCursorPos(&at) && PtInRect(&r, at);
            if (g_trial) if (const auto told = reinterpret_cast<uintptr_t>(GetPropW(g_window, L"mouse"))) { at = { r.left + static_cast<LONG>(told & 0xFFFF), r.top + static_cast<LONG>(told >> 16) }; here = true; }
            if (here) io.AddMousePosEvent(static_cast<float>(at.x - r.left), static_cast<float>(at.y - r.top)); else io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        }
        if (test) {   // <picture>_play.txt: "ms m|c x y" (mouse, click) and "ms k key 0" (a key of the price check) lines, as if a player did it
            static std::ifstream play(fs::path(picture + L"_play.txt")); static ULONGLONG due = 0; static char what = 0; static int x = 0, y = 0; static bool down = false;
            if (down) { io.AddMouseButtonEvent(0, false); down = false; }
            else if (!what && !(play >> due >> what >> x >> y)) what = 0;
            if (what && GetTickCount64() - start >= due) {
                if (what == 'f' || what == 'g') SetEnvironmentVariableA(what == 'f' ? "MARKET_TEST_KEY" : "MARKET_TEST_PAD", std::to_string(x).c_str());   // held from here on; 0 lets go
                else if (what == 'k') { DWORD pid = 0; for (HWND keys = nullptr; pid != GetCurrentProcessId() && (keys = FindWindowExW(HWND_MESSAGE, keys, L"STATIC", L"MarketPricerKeys"));) if (GetWindowThreadProcessId(keys, &pid); pid == GetCurrentProcessId()) PostMessageW(keys, WM_HOTKEY, x, 0); }
                else io.AddMousePosEvent(static_cast<float>(x), static_cast<float>(y));
                if (what == 'c') { io.AddMouseButtonEvent(0, true); down = true; }
                what = 0;
            }
        }
        if (test) io.DisplaySize = { static_cast<float>(g_w), static_cast<float>(g_h) };
        ImGui::NewFrame();
        // Over the game this window is as large as the game: with the menu open it takes the mouse only where something is drawn.
        SetClicks(g_menu && (!game || io.WantCaptureMouse), layer && io.WantCaptureMouse);
        io.MouseDrawCursor = false;
        for (const Plugin& p : g_plugins) p.Draw();   // also without the game: the plugins look for themselves
        if (g_menu) DrawMenu(game); else if (GetTickCount64() < g_noticeUntil) DrawNotice();
        ImGui::Render();
        const float clear[4]{}; g_context->OMSetRenderTargets(1, &g_target, nullptr); g_context->ClearRenderTargetView(g_target, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        ++frames;
        const ULONGLONG t = GetTickCount64() - start;
        if (static bool copied = false; test && !copied && t > 1500) {   // <picture>_copied.txt: "x y text" lines, as if the player copied these items
            copied = true;
            std::ifstream f(fs::path(picture + L"_copied.txt"));
            float x, y;
            for (std::string line; f >> x >> y && std::getline(f, line);) { for (char& ch : line) if (ch == '|') ch = '\n'; g_game.Copied(line.substr(1), x, y); }
        }
        if (test) {   // the game's picture, then one of each tab
            const int phase = t < length / 2 ? -1 : static_cast<int>((std::min)((t - length / 2) * 6 / length, ULONGLONG{ 2 }));
            if (phase != g_testTab || t >= length) { SavePicture(picture + (g_testTab < 0 ? L"_game" : g_testTab == 0 ? L"_tab0" : g_testTab == 1 ? L"_tab1" : L"_tab2") + L".ppm"); g_testTab = phase; }
            if (t >= length) g_quit = true;
        }
        if (g_drag) { g_drag = false; ReleaseCapture(); SendMessageW(g_window, WM_NCLBUTTONDOWN, HTCAPTION, 0); io.AddMouseButtonEvent(0, false); }
        if (test) Sleep(15); else if (!want) Sleep(60); else if (g_swap->Present(1, 0) == DXGI_STATUS_OCCLUDED) Sleep(50);
    }
    if (test) {
        const auto seen = g_game.Look(); const auto st = g_prices->Get();
        std::ostringstream s; s << "frames " << frames << ", scan " << seen->ms << " ms, nodes " << seen->nodes << ", entities " << seen->entities << ", prices " << st.count << ' ' << st.league << ' ' << st.problem << "\narea " << g_frame.areaId << " level " << g_frame.level << " town " << g_frame.town << " controller " << g_frame.controller << "\n";
        for (const Bag& b : seen->bags) s << "bag " << b.id << ": " << b.items.size() << " items\n";
        s << "monsters " << seen->monsters.size() << " stash " << seen->stash << " hash " << g_frame.areaHash << "\n";
        for (const Grid& g : seen->grids) for (const Tile& t2 : g.tiles) s << "inventory " << g.id << ": " << t2.item.base << " | " << t2.item.unique << " | rarity " << t2.item.rarity << " identified " << t2.item.identified << " stack " << t2.item.stack << " level " << t2.item.level << " at " << t2.rect.x << "," << t2.rect.y << " " << t2.rect.w << "x" << t2.rect.h << "\n";
        const auto ses = g_game.Now();
        const auto jewel = [&](const Item& i) {   // a jewel wherever it lies, with its modifiers
            if (i.path.find("Jewel") == std::string::npos) return;
            s << "jewel " << i.base << " | " << i.unique << " | rarity " << i.rarity << "\n";
            for (const auto& m : g_game.Mods(ses->mem, i.at)) { s << "    " << m.list << " " << m.id; for (const int v : m.values) s << " " << v; s << "\n"; }
        };
        if (ses) for (const Bag& b : seen->bags) for (const Item& i : b.items) jewel(i);
        if (ses) for (const Bag& b : g_game.Tabs(ses->mem, g_frame)) {
            for (const Item& i : b.items) jewel(i);
            float worth = 0; int priced = 0;
            for (const Item& i : b.items) { PriceResultAbi p; if (PriceOf(i.unique.empty() ? i.base : i.unique, p)) { worth += p.chaos * i.stack; ++priced; } }
            s << "tab " << b.id << ": " << b.w << "x" << b.h << ", " << b.items.size() << " items, " << priced << " listed, " << worth << " chaos\n";
        }
        for (const Drop& d : seen->drops) { const auto i = ReadItem(d.inner); float x = 0, y = 0; g_game.ToScreen(g_frame, d.x, d.y, d.z, x, y); s << "ground: " << (i ? i->base + " | " + i->unique : "?") << " at " << x << "," << y << "\n"; }
        for (const Grid& g : seen->grids) for (const Tile& t2 : g.tiles) for (const auto& m : ses ? g_game.Mods(ses->mem, t2.item.at) : std::vector<Game::Rolled>()) {
            s << "  " << t2.item.base << ": " << m.id << " -> ";
            if (m.type) for (const ModLine& l : m.type->lines) s << Texts::Fill(l, l.first >= 0 && l.first < (int)m.values.size() ? (float)m.values[l.first] : 0, l.second >= 0 && l.second < (int)m.values.size() ? (float)m.values[l.second] : 0) << " / ";
            s << "\n";
        }
        std::ofstream(fs::path(picture + L".txt"), std::ios::binary) << s.str();
    }
    ShowWindow(g_window, SW_HIDE);
    if (!test) Tray(NIM_DELETE);
    SetEvent(stop); worker.join(); CloseHandle(stop);
    for (Plugin& p : g_plugins) p.Unload();
    g_prices.reset(); g_updater.reset();
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    if (g_target) g_target->Release();
    g_swap->Release(); g_context->Release(); g_device->Release();
    DestroyWindow(g_window);
    if (g_restart) {
        if (only) CloseHandle(only);
        STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{}; std::wstring line = GetCommandLineW();
        if (CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    }
    return 0;
}
