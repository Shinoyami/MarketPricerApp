// What the client knows of the running game: state, area, camera, windows, items. Everything that is read is checked,
// for the places move with game patches: what does not check out is left out, never guessed.
#pragma once
#include "Memory.h"
#include "Runes.h"
#include "Texts.h"
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_set>

struct Offsets {
    std::map<std::string, uint32_t> at;
    std::map<std::string, std::string> find;
    std::map<std::string, std::vector<int>> path;
    void Load(const std::filesystem::path& file) {
        std::ifstream f(file);
        for (std::string line; std::getline(f, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream s(line); std::string name; s >> name;
            if (name.starts_with("find_")) { const size_t a = line.find('"'), b = line.rfind('"'); if (a < b) find[name] = line.substr(a + 1, b - a - 1); }
            else if (name.starts_with("path_")) { path[name].clear(); for (int i; s >> i;) path[name].push_back(i); }
            else { uint32_t v = 0; if (s >> std::hex >> v) at[name] = v; }
        }
    }
    uint32_t operator[](const char* name) const { const auto it = at.find(name); return it == at.end() ? 0 : it->second; }
};

struct Rect { float x = 0, y = 0, w = 0, h = 0; float Right() const { return x + w; } float Bottom() const { return y + h; } bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; } };

struct Item {
    Addr at = 0;
    std::string path, base, unique;       // the unique name: also of an unidentified one when its picture tells it
    int rarity = -1, stack = 1;           // -1: carries no modifiers (currency, gems)
    bool identified = true;
    int level = 0, required = 0;          // 0 when not known (see Learner)
    bool corrupted = false, mirrored = false;
};
struct Tile { Item item; Rect rect, cell; };   // cell: within its window, wherever that is scrolled to; the rect is empty when out of view
struct Grid { int id = 0; Rect rect; std::vector<Tile> tiles; };
struct Drop { uint32_t id = 0; Addr at = 0, inner = 0; float x = 0, y = 0, z = 0; };
struct Monster { uint32_t id = 0; Addr at = 0; int rarity = 0; bool friendly = false; float x = 0, y = 0, z = 0; std::string path; };
struct Bag { int id = 0, w = 0, h = 0; Addr at = 0; std::vector<Item> items; std::vector<int> cells; };   // by the character's own lists: also while no window shows it
struct Ritual { int tribute = -1, left = -1; };   // below "Ritual Encounter"; -1: not shown
struct Seen { std::vector<Monster> monsters; std::vector<Bag> bags; bool stash = false; Ritual ritual; uint64_t stamp = 0, area = 0; std::vector<Grid> grids; std::vector<Drop> drops; std::vector<Station> stations; std::shared_ptr<const std::vector<Bag>> tabs; int nodes = 0, entities = 0; double ms = 0; };

// The game tells an item's level, requirement, corruption and mirroring only at places nobody has written down. When
// the player copies an item (Ctrl+C), the text names them: the place that agrees with every copied item is the one.
class Learner {
public:
    enum Field { Level, Required, Corrupted, Mirrored, Count };
    static constexpr const char* kNames[Count] = { "item_level", "required_level", "corrupted", "mirrored" };
    static constexpr size_t kMods = 0x400, kBase = 0x200;
    struct Place { int part = 0; uint32_t at = 0; };   // part 0: Mods, 1: Base

    void Load(const std::filesystem::path& file) {
        m_file = file;
        std::ifstream f(file);
        for (std::string name, part; f >> name >> part;) { uint32_t at = 0; f >> std::hex >> at >> std::dec; for (int i = 0; i < Count; ++i) if (name == kNames[i]) m_known[i] = Place{ part == "base", at }; }
    }
    std::optional<Place> Known(Field f) const { const std::lock_guard lock(m_lock); return m_known[f]; }
    int Samples(Field f) const { const std::lock_guard lock(m_lock); return static_cast<int>(m_values[f].size()); }
    void Forget() { const std::lock_guard lock(m_lock); for (int i = 0; i < Count; ++i) { m_known[i].reset(); m_open[i].clear(); m_values[i].clear(); } Save(); }

    // `parts`: the memory of the Mods and the Base component of the copied item.
    void Teach(Field f, int value, const std::vector<uint8_t> (&parts)[2]) {
        const std::lock_guard lock(m_lock);
        const bool number = f == Level || f == Required;
        const auto value_at = [&](const Place& p) -> int {
            const auto& b = parts[p.part];
            if (p.at + (number ? 4 : 1) > b.size()) return -1;
            if (!number) return b[p.at];
            int v; std::memcpy(&v, b.data() + p.at, 4); return v;
        };
        if (m_known[f] && value_at(*m_known[f]) == value) return;
        if (m_known[f]) { m_known[f].reset(); m_values[f].clear(); m_open[f].clear(); }   // the game changed
        if (m_values[f].empty()) {
            for (int part = 0; part < 2; ++part) for (uint32_t at = 0x18; at < parts[part].size(); at += number ? 4 : 1) if (value_at({ part, at }) == value) m_open[f].push_back({ part, at });
        } else std::erase_if(m_open[f], [&](const Place& p) { return value_at(p) != value; });
        m_values[f].push_back(value);
        if (m_open[f].empty()) { m_values[f].clear(); return; }   // a wrong sample: from the start
        const std::set<int> kinds(m_values[f].begin(), m_values[f].end());
        const size_t n = m_values[f].size();
        // Several places that always agree hold the same thing: the first is as good as the others.
        // A yes or no agrees by chance with a few items: more of them, and two of each.
        const auto yes = static_cast<size_t>(std::count(m_values[f].begin(), m_values[f].end(), 1));
        if (kinds.size() >= 2 && (number ? kinds.size() >= 3 || m_open[f].size() == 1 : n >= 6 && yes >= 2 && n - yes >= 2)) { m_known[f] = m_open[f].front(); Save(); }
    }

private:
    void Save() const {
        if (m_file.empty()) return;
        std::error_code ec; std::filesystem::create_directories(m_file.parent_path(), ec);
        std::ofstream f(m_file);
        for (int i = 0; i < Count; ++i) if (m_known[i]) f << kNames[i] << ' ' << (m_known[i]->part ? "base" : "mods") << ' ' << std::hex << m_known[i]->at << std::dec << '\n';
    }
    mutable std::mutex m_lock;
    std::filesystem::path m_file;
    std::optional<Place> m_known[Count];
    std::vector<Place> m_open[Count];
    std::vector<int> m_values[Count];
};

class Game {
public:
    static constexpr int kInventory = 1, kDevice = 14, kStash = 27, kRitual = 10001, kShop = 10003, kBox = 10004, kMerchant = 10100;

    struct Session { Memory mem; Addr states = 0, counter = 0, cull = 0; };
    using Ses = std::shared_ptr<const Session>;
    struct Frame {   // read once a frame
        bool attached = false, inGame = false, town = false, hideout = false;
        int state = 12, level = 0, controller = -1; uint64_t area = 0;
        float width = 0, height = 0; int cull = 0;
        float matrix[16]{};
        Addr ui = 0, areaAt = 0;
        std::string areaId, areaHash;
        Addr player = 0, playerPart = 0; float px = 0, py = 0, pz = 0;
    };
    static constexpr float kGrid = 250.0f / 23.0f;   // the world's units in one cell of the area's grid

    Offsets o;
    Texts texts;
    Learner learner;
    Runes runes;

    Ses Now() const { const std::lock_guard lock(m_lock); return m_session; }
    Frame Last() const { const std::lock_guard lock(m_lock); return m_frame; }
    std::shared_ptr<const Seen> Look() const { const std::lock_guard lock(m_lock); return m_seen; }
    // What the game shows below "Ritual Encounter": the tribute to spend and the rituals left in the map; -1: not shown.
    Ritual RitualNow() const { m_ritualAsked = GetTickCount64(); const auto seen = Look(); return seen->area == Last().area ? seen->ritual : Ritual{}; }
    std::filesystem::path ritualReport;   // where the texts found are written when set, to find the words again after a game patch
    std::string Problem() const { const std::lock_guard lock(m_lock); return m_problem; }

    bool Attach(DWORD pid) {
        auto s = std::make_shared<Session>();
        std::string problem;
        if (!s->mem.Open(pid)) problem = "The game could not be opened. If it runs as administrator, start this program as administrator too.";
        else {
            const auto code = s->mem.Code();
            const auto find = [&](const char* name) { const auto it = o.find.find(name); return it == o.find.end() ? Addr{ 0 } : Memory::Find(code, it->second); };
            s->states = find("find_states");
            s->counter = find("find_area_counter");
            s->cull = find("find_cull");
            if (!s->cull) s->cull = find("find_cull_2");
            if (!s->states) problem = "This version of the game is not known yet: data/offsets.txt has to be updated.";
        }
        const std::lock_guard lock(m_lock);
        m_problem = problem;
        m_frame = {}; m_seen = std::make_shared<Seen>();
        m_session = problem.empty() ? s : nullptr;
        return problem.empty();
    }
    void Detach() { const std::lock_guard lock(m_lock); m_session.reset(); m_frame = {}; m_seen = std::make_shared<Seen>(); m_problem.clear(); }

    // Every frame.
    Frame Update(float width, float height) {
        const Ses s = Now();
        Frame f; f.width = width; f.height = height;
        const Frame before = Last();
        if (s) {
            const Memory& m = s->mem;
            f.attached = true;
            f.cull = s->cull ? m.Get<int>(s->cull) : 0;
            if (f.cull < 0 || f.cull > width / 2) f.cull = 0;
            f.area = 1 + (s->counter ? m.Get<uint32_t>(s->counter) : 0);
            const Addr states = m.Ptr(s->states);
            Addr list[13 * 2]{}; Addr current[3]{};
            if (states && m.Read(states + o["state_list"], list, sizeof(list)) && m.Read(states + o["state_current"], current, sizeof(current)) && Sane(current[1]) && current[1] >= current[0] + 0x10) {
                const Addr now = m.Ptr(current[1] - 0x10);
                for (int i = 0; i < 13; ++i) if (now && list[i * 2] == now) f.state = i;
                const Addr game = list[4 * 2];
                if ((f.state == 4 || f.state == 3) && Sane(game)) {
                    f.inGame = f.state == 4;
                    f.areaAt = m.Ptr(game + o["ingame_area"]);
                    f.ui = m.Ptr(game + o["ingame_ui"]);
                    f.level = m.Get<uint8_t>(f.areaAt + o["area_level"]);
                    char hash[16]; std::snprintf(hash, sizeof(hash), "%08X", m.Get<uint32_t>(f.areaAt + o["area_hash"])); f.areaHash = hash;
                    f.player = m.Ptr(f.areaAt + o["area_player"]);
                    if (f.player && f.player == before.player && f.area == before.area && before.playerPart) { f.playerPart = before.playerPart; }
                    else { const auto parts = Parts(m, f.player); const auto a = parts.find("Player"), b = parts.find("Render"); f.playerPart = a == parts.end() ? 0 : a->second; m_playerLook = b == parts.end() ? 0 : b->second; }
                    if (float at[3]{}; m_playerLook && m.Read(m_playerLook + o["render_position"], at, sizeof(at))) { f.px = at[0]; f.py = at[1]; f.pz = at[2]; }
                    if (const Addr input = m.Ptr(game + o["ingame_input"])) { const uint8_t mode = m.Get<uint8_t>(input + o["input_mode"], 0xFF); f.controller = mode <= 1 ? mode : -1; }
                    const Addr world = m.Ptr(game + o["ingame_world"]);
                    m.Read(world + o["world_camera"] + o["camera_matrix"], f.matrix, sizeof(f.matrix));
                    if (before.area == f.area && before.areaAt == f.areaAt && !before.areaId.empty()) { f.areaId = before.areaId; f.town = before.town; f.hideout = before.hideout; }
                    else if (const Addr row = m.Ptr(m.Ptr(world + o["world_camera"]) + o["world_area_row"])) {
                        f.areaId = m.Wide(m.Ptr(row));
                        const std::string id = Texts::Lower(f.areaId);
                        f.town = m.Get<uint8_t>(row + 0x14) == 1;
                        f.hideout = id.find("hideout") != std::string::npos && id.find("map") == std::string::npos;
                    }
                }
            }
        }
        const std::lock_guard lock(m_lock);
        m_frame = f;
        return f;
    }

    bool ToScreen(const Frame& f, float x, float y, float z, float& sx, float& sy) const {
        const float* m = f.matrix;
        const float w = x * m[3] + y * m[7] + z * m[11] + m[15];
        if (!(std::abs(w) > 1e-6f) || w < 0) return false;
        sx = ((x * m[0] + y * m[4] + z * m[8] + m[12]) / w + 1) * f.width / 2;
        sy = (1 - (x * m[1] + y * m[5] + z * m[9] + m[13]) / w) * f.height / 2;
        return sx >= 0 && sy >= 0 && sx <= f.width && sy <= f.height;
    }

    // ---- The interface ----
    struct Element { bool ok = false; Addr at = 0, parent = 0; float x = 0, y = 0, mx = 0, my = 0, scale = 1, w = 0, h = 0; uint32_t flags = 0; uint8_t index = 0; bool Visible() const { return flags & (1u << 11); } };
    Element Ui(const Memory& m, Addr at) const {
        Element e; e.at = at;
        uint8_t raw[0x300];
        const uint32_t size = o["ui_size"] + 8;
        if (!Sane(at) || size > sizeof(raw) || !m.Read(at, raw, size)) return e;
        const auto take = [&](const char* name, auto& v, uint32_t more = 0) { std::memcpy(&v, raw + (std::min)(o[name] + more, size - static_cast<uint32_t>(sizeof(v))), sizeof(v)); };
        Addr self = 0;
        take("ui_self", self);
        take("ui_parent", e.parent); take("ui_position", e.x); take("ui_position", e.y, 4); take("ui_modifier", e.mx); take("ui_modifier", e.my, 4);
        take("ui_scale", e.scale); take("ui_flags", e.flags); take("ui_scale_index", e.index); take("ui_size", e.w); take("ui_size", e.h, 4);
        if (!Sane(e.parent)) e.parent = 0;
        e.ok = self == at && std::isfinite(e.x + e.y + e.w + e.h + e.scale + e.mx + e.my);
        return e;
    }
    std::vector<Addr> Children(const Memory& m, Addr at) const { return Sane(at) ? m.Vector<Addr>(at + o["ui_children"], 4096) : std::vector<Addr>(); }
    void Scale(const Frame& f, const Element& e, float& sx, float& sy) const {
        const float a = (f.width - 2.0f * f.cull) / 2560.0f, b = f.height / 1600.0f;
        sx = e.scale * (e.index == 1 || e.index == 3 ? a : e.index == 2 ? b : 1.0f);
        sy = e.scale * (e.index == 1 ? a : e.index == 2 || e.index == 3 ? b : 1.0f);
    }
    // Where elements lie; what is known of the ancestors is kept for the elements after.
    struct Places { std::unordered_map<Addr, std::pair<Element, std::pair<float, float>>> known; std::vector<Addr> scrolled; };   // scrolled: moved by their parent without saying so
    std::optional<Rect> Where(const Memory& m, const Frame& f, Addr at, Places& p, int depth = 0) const {
        const auto* e = Place(m, f, at, p, depth);
        if (!e) return std::nullopt;
        float sx, sy; Scale(f, e->first, sx, sy);
        return Rect{ e->second.first + f.cull, e->second.second, e->first.w * sx, e->first.h * sy };
    }
    bool VisibleAll(const Memory& m, Addr at) const {
        for (int i = 0; i < 64 && at; ++i) { const Element e = Ui(m, at); if (!e.ok || !e.Visible()) return false; at = e.parent; }
        return !at;
    }
    std::string Text(const Memory& m, Addr at) const {
        for (const char* name : { "ui_text", "ui_text_2", "ui_id" }) if (std::string s = m.String(at + o[name], 2048); !s.empty()) return s;
        return {};
    }

    // ---- Items ----
    std::map<std::string, Addr> Parts(const Memory& m, Addr item) const {
        std::map<std::string, Addr> out;
        struct Named { Addr name; int32_t index, pad; };
        const Addr details = m.Ptr(item + o["entity_details"]), names = m.Ptr(details + o["details_names"]);
        if (!details || !names) return out;
        const auto parts = m.Vector<Addr>(item + o["entity_parts"], 64);
        const auto list = m.Vector<Named>(names + o["names_list"], 64);
        for (const Named& n : list) {
            if (n.index < 0 || static_cast<size_t>(n.index) >= parts.size() || !Sane(n.name)) continue;
            if (m.Get<Addr>(parts[n.index] + 8) == item) out[PartName(m, n.name)] = parts[n.index];   // the part names its owner
        }
        return out;
    }
    std::string Path(const Memory& m, Addr entity) const {
        const Addr details = m.Ptr(entity + o["entity_details"]);
        std::string s = details ? m.String(details + o["details_path"], 256) : std::string();
        return s.starts_with("Metadata/") ? s.substr(0, s.find('@')) : std::string();
    }
    std::optional<Item> Read(const Memory& m, Addr at) const {
        Item i; i.at = at;
        if (!Sane(at) || !(i.path = Path(m, at)).starts_with("Metadata/Items/")) return std::nullopt;
        const auto parts = Parts(m, at);
        const auto part = [&](const char* name) { const auto it = parts.find(name); return it == parts.end() ? Addr{ 0 } : it->second; };
        const Addr base = part("Base"), mods = part("Mods");
        if (!base) return std::nullopt;
        // The game's own name tells the gem levels apart that share one path.
        const std::string shown = m.Wide(m.Ptr(m.Ptr(base + o["base_row"]) + o["base_row_name"]));
        const ItemType* type = texts.Item(i.path);
        i.base = !type || shown.starts_with(type->name + " (") ? shown : type->name;
        if (i.base.empty()) return std::nullopt;
        if (type) i.required = type->level;
        if (const Addr stack = part("Stack")) { const int n = m.Get<int>(stack + o["stack_count"]); i.stack = n > 0 && n <= 1000000 ? n : 1; }
        if (mods) {
            const int rarity = m.Get<int>(mods + o["mods_rarity"], -1);
            if (rarity < 0 || rarity > 3) return std::nullopt;
            i.rarity = rarity;
            i.identified = m.Get<uint8_t>(mods + o["mods_identified"]) != 0;
            const auto told = [&](Learner::Field f) -> int {
                const auto p = learner.Known(f);
                if (!p) return -1;
                const Addr from = (p->part ? base : mods) + p->at;
                return f <= Learner::Required ? m.Get<int>(from, -1) : m.Get<uint8_t>(from, 0);
            };
            if (const int v = told(Learner::Level); v > 0 && v <= 100) i.level = v;
            if (const int v = told(Learner::Required); v >= 0 && v <= 100) i.required = v;
            i.corrupted = told(Learner::Corrupted) == 1;
            i.mirrored = told(Learner::Mirrored) == 1;
            if (rarity == 3) {
                if (i.identified) {
                    const auto names = m.Vector<std::array<Addr, 2>>(mods + o["mods_names"], 8);
                    if (names.size() == 1) i.unique = m.Wide(m.Ptr(names[0][0] + 4));
                    if (i.unique.empty() && names.size() == 1) i.unique = m.Wide(m.Ptr(names[0][0]));
                }
                if (const Addr look = part("RenderItem")) {
                    std::string art = Texts::Lower(m.String(look + o["renderitem_art"], 256));
                    if (art.ends_with(".dds")) art.resize(art.size() - 4);
                    i.unique = texts.UniqueName(i.unique, art);
                }
            }
        }
        return i;
    }
    struct Rolled { const ModType* type; std::string id; int list; std::vector<int> values; };
    std::vector<Rolled> Mods(const Memory& m, Addr item) const {
        std::vector<Rolled> out;
        const auto parts = Parts(m, item);
        const auto it = parts.find("Mods");
        if (it == parts.end()) return out;
        const uint32_t size = o["mod_size"];
        for (int list = 0; list < 5; ++list) {
            const auto raw = m.Vector<uint8_t>(it->second + o["mods_lists"] + list * 0x18, size * 64);
            for (size_t at = 0; size >= 0x30 && at + size <= raw.size(); at += size) {
                Rolled r; r.list = list;
                Addr v[3]{}, row = 0;
                std::memcpy(v, raw.data() + at, sizeof(v)); std::memcpy(&row, raw.data() + at + o["mod_row"], sizeof(row));
                if (Sane(v[0]) && v[1] > v[0] && (v[1] - v[0]) % 4 == 0 && v[1] - v[0] <= 64) { r.values.resize((v[1] - v[0]) / 4); if (!m.Read(v[0], r.values.data(), v[1] - v[0])) r.values.clear(); }
                if (r.values.empty()) { int one = 0; std::memcpy(&one, raw.data() + at + o["mod_value"], 4); r.values.push_back(one); }
                r.id = m.Wide(m.Ptr(row));
                if (r.id.empty()) continue;
                r.type = texts.Mod(r.id);
                out.push_back(std::move(r));
            }
        }
        return out;
    }
    std::optional<std::array<int, 4>> Defences(const Memory& m, Addr item) const {   // armour, evasion, energy shield, ward
        const auto parts = Parts(m, item);
        const auto it = parts.find("Armour");
        if (it == parts.end()) return std::nullopt;
        int v[4]{};
        const Addr row = m.Ptr(it->second + o["armour_row"]);
        if (row && m.Read(row + o["armour_values"], v, sizeof(v)) && std::all_of(v, v + 4, [](int n) { return n >= 0 && n < 20000; }) && v[0] + v[1] + v[2] + v[3]) return std::array{ v[1], v[0], v[2], v[3] };
        if (const ItemType* t = texts.Item(Path(m, item))) return t->defences;
        return std::nullopt;
    }

    // ---- The reading of all windows and drops, on the worker's thread ----
    void Scan() {
        const Ses s = Now();
        const Frame f = Last();
        if (!s) return;   // Detach has emptied it
        if (!f.inGame || !f.ui || !f.areaAt || f.width < 100) return;   // a pause or a loading screen: nothing vanished
        const auto began = std::chrono::steady_clock::now();
        LARGE_INTEGER a, b, q; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
        const Memory& m = s->mem;
        auto seen = std::make_shared<Seen>();
        seen->area = f.area;
        // The moment the scan began.
        m_stamp = (std::max)(m_stamp + 1, static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(began.time_since_epoch()).count()));
        seen->stamp = m_stamp;
        std::map<int, Grid> grids;
        const auto owners = Owners(m, f);
        if (f.controller == 1) {   // its windows have places of their own: all that is open is looked through
            Panel(m, f, f.ui, kStash, owners, grids, seen->nodes, 20000);
        } else {
            for (const auto& [name, id] : { std::pair{ "root_left", kStash }, { "root_right", kInventory } })
                if (const Addr panel = m.Ptr(f.ui + o[name]); panel && VisibleAll(m, panel)) { seen->stash |= id == kStash; Panel(m, f, panel, id, owners, grids, seen->nodes, 8000); }
            for (const auto& [name, id] : { std::pair{ "path_ritual", kRitual }, { "path_shop", kShop } }) if (const Addr grid = Follow(m, f.ui, name)) Panel(m, f, grid, id, owners, grids, seen->nodes, 2000);
        }
        // The hideout merchant's window has no known place: whatever else is open there and shows items. What lies in the
        // windows above, or is carried or worn, is not looked at twice.
        if (f.controller != 1 && (f.town || f.hideout)) {
            const Addr left = m.Ptr(f.ui + o["root_left"]), right = m.Ptr(f.ui + o["root_right"]);
            const auto child = [&](const char* name) { const auto it = o.path.find(name); return it == o.path.end() || it->second.empty() ? -1 : it->second[0]; };
            const int ritual = child("path_ritual"), shop = child("path_shop");
            const auto kids = Children(m, f.ui);
            std::map<int, Grid> other;
            int looked = 0;
            for (int i = 0; i < static_cast<int>(kids.size()) && looked < 6000; ++i)
                if (kids[i] != left && kids[i] != right && i != ritual && i != shop && Sane(kids[i]) && Ui(m, kids[i]).Visible()) Panel(m, f, kids[i], kMerchant, owners, other, looked, 3000, true);
            seen->nodes += looked;
            if (const auto it = other.find(kMerchant); it != other.end()) grids[kMerchant] = std::move(it->second);
        }
        // The map device opens where the stash does. A few waystones or tablets and nothing else: the device.
        if (const auto it = grids.find(kStash); it != grids.end() && it->second.tiles.size() <= 4 && std::all_of(it->second.tiles.begin(), it->second.tiles.end(), [](const Tile& t) {
                return t.item.path.starts_with("Metadata/Items/Maps/") || t.item.path.starts_with("Metadata/Items/TowerAugment/"); })) {
            Grid g = std::move(it->second);
            grids.erase(it);
            g.id = kDevice;
            grids.insert_or_assign(kDevice, std::move(g));
        }
        const auto other = [](const auto& p) { return p.first == kDevice || (p.first > 16 && p.first < kRitual && p.first != kStash && p.first != 102 && (p.first < 80 || p.first > 89)); };   // not what is worn
        seen->stash = grids.count(kStash) || (seen->stash && std::none_of(grids.begin(), grids.end(), other));
        if (f.controller == 1 && seen->stash && !f.town && !f.hideout) seen->stash = IsStash(m, f, grids[kStash]);
        seen->ritual = FindRitual(m, f);
        for (auto& [id, g] : grids) if (!g.tiles.empty()) seen->grids.push_back(std::move(g));
        Carried(m, f, *seen);
        if (!grids.count(kStash)) m_tabs = nullptr;
        else if (!m_tabs || began - m_tabsAt > std::chrono::seconds(1)) { m_tabsAt = began; m_tabs = std::make_shared<const std::vector<Bag>>(StashTabs(m, f)); }
        seen->tabs = m_tabs;
        Entities(m, f, *seen);
        QueryPerformanceCounter(&b);
        seen->ms = 1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(q.QuadPart);
        const std::lock_guard lock(m_lock);
        if (m_session == s) m_seen = seen;
    }

    std::vector<Bag> Tabs(const Memory& m, const Frame& f) const { return StashTabs(m, f); }   // for --test: also while the stash is closed

    // The player copied an item: `text` is the game's, the pointer lies on the item.
    bool Copied(const std::string& text, float x, float y) {
        const Ses s = Now(); const auto seen = Look();
        if (!s || !text.starts_with("Item Class:")) return false;
        for (const Grid& g : seen->grids) for (const Tile& t : g.tiles) {
            if (!t.rect.Has(x, y) || text.find(t.item.base) == std::string::npos) continue;
            const auto parts = Parts(s->mem, t.item.at);
            std::vector<uint8_t> raw[2];
            const auto take = [&](const char* name, std::vector<uint8_t>& to, size_t size) {
                const auto it = parts.find(name);
                if (it == parts.end()) return;
                for (to.resize(size); !to.empty() && !s->mem.Read(it->second, to.data(), to.size());) to.resize(to.size() / 2);
            };
            take("Mods", raw[0], Learner::kMods); take("Base", raw[1], Learner::kBase);
            if (raw[0].empty()) return false;
            const auto number = [&](const char* before) { const size_t at = text.find(before); return at == std::string::npos ? 0 : std::atoi(text.c_str() + at + std::strlen(before)); };
            const auto line = [&](const char* word) { const size_t at = text.find(std::string("\n") + word); const size_t end = at == std::string::npos ? at : at + 1 + std::strlen(word); return end != std::string::npos && (end >= text.size() || text[end] == '\r' || text[end] == '\n'); };
            { const std::lock_guard lock(m_copiedLock); if (!m_copied.insert(text).second) return true; if (m_copied.size() > 500) m_copied.clear(); }   // the same item again teaches nothing
            if (const int v = number("Item Level: ")) learner.Teach(Learner::Level, v, raw);
            if (const int v = number("Requires: Level ")) learner.Teach(Learner::Required, v, raw);
            learner.Teach(Learner::Corrupted, line("Corrupted") || line("Twice Corrupted"), raw);
            learner.Teach(Learner::Mirrored, line("Mirrored"), raw);
            return true;
        }
        return false;
    }

private:
    const std::pair<Element, std::pair<float, float>>* Place(const Memory& m, const Frame& f, Addr at, Places& p, int depth) const {
        if (const auto it = p.known.find(at); it != p.known.end()) return it->second.first.ok ? &it->second : nullptr;
        const Element e = Ui(m, at);
        float x = 0, y = 0, sx, sy;
        Scale(f, e, sx, sy);
        if (e.ok && e.parent && depth < 64) if (const auto* up = Place(m, f, e.parent, p, depth + 1)) {
            x = up->second.first; y = up->second.second;
            if ((e.flags & (1u << 10)) || std::find(p.scrolled.begin(), p.scrolled.end(), at) != p.scrolled.end()) { float ux, uy; Scale(f, up->first, ux, uy); x += up->first.mx * ux; y += up->first.my * uy; }
        }
        const auto& put = p.known[at] = { e, { x + e.x * sx, y + e.y * sy } };
        return e.ok ? &put : nullptr;
    }
    std::string PartName(const Memory& m, Addr at) const {   // a few dozen names, all in the game's own data
        const std::lock_guard lock(m_namesLock);
        const auto it = m_names.find(at);
        if (it != m_names.end()) return it->second;
        const std::string s = m.Narrow(at, 48);
        if (m_names.size() > 5000) m_names.clear();
        return m_names[at] = s;
    }
    Addr Follow(const Memory& m, Addr at, const char* name) const {
        const auto it = o.path.find(name);
        if (it == o.path.end()) return 0;
        for (const int i : it->second) {
            const auto kids = Children(m, at);
            if (!Ui(m, at).Visible() || i < 0 || static_cast<size_t>(i) >= kids.size()) return 0;
            at = kids[i];
        }
        return Ui(m, at).Visible() ? at : 0;
    }
    // Which inventory an item lies in, by the character's own lists: 1 the backpack, 2 to 12 what is worn. Of the later
    // ones only the small ones, such as the map device's and the skill gems': the large ones can be stash tabs.
    std::unordered_map<Addr, int> Owners(const Memory& m, const Frame& f) const {
        struct Row { int32_t id, pad; Addr first, second; };
        std::unordered_map<Addr, int> out;
        const auto players = m.Vector<Addr>(m.Ptr(f.areaAt + o["area_server"]) + o["server_players"], 64);
        if (players.empty() || !Sane(players[0])) return out;
        for (const Row& r : m.Vector<Row>(players[0] + o["player_inventories"], 512)) {
            if (r.id < 1 || r.id > 120 || !Sane(r.first)) continue;
            int box[2]{};
            if (!m.Read(r.first + o["inventory_size"], box, sizeof(box)) || box[0] < 1 || box[1] < 1 || box[0] * box[1] > 1200 || (r.id > 26 && (r.id == kStash || box[0] * box[1] > 9))) continue;
            for (const Addr entry : m.Vector<Addr>(r.first + o["inventory_items"], 1200)) if (const Addr item = Sane(entry) ? m.Ptr(entry) : 0) out[item] = r.id;
        }
        return out;
    }

    struct Scroll { Addr content = 0; float shift = 0, top = 0, bottom = 0; };
    // A list that scrolls: its content lies second, the bar third, the bar's handle first in it.
    Scroll Scrolled(const Memory& m, const Frame& f, const std::vector<Addr>& kids, Places& p) const {
        if (kids.size() < 3) return {};
        const Element bar = Ui(m, kids[2]);
        if (!bar.ok || !bar.Visible()) return {};
        const auto in = Children(m, kids[2]);
        if (in.empty()) return {};
        const auto c = Where(m, f, kids[1], p), h = Where(m, f, kids[2], p), t = Where(m, f, in[0], p);
        if (!c || !h || !t || h->w < 4 || h->w > 64 || h->h < 40 || t->w < 2 || t->w > h->w * 1.5f || t->h < 8 || t->h >= h->h || c->h <= h->h + 1 || h->x < c->x || t->y < h->y - 2 || t->Bottom() > h->Bottom() + 2) return {};
        return { kids[1], std::clamp((t->y - h->y) / (h->h - t->h), 0.0f, 1.0f) * (c->h - h->h), h->y, h->Bottom() };
    }
    // The item tiles below an element, visible ones only.
    void Panel(const Memory& m, const Frame& f, Addr root, int id, const std::unordered_map<Addr, int>& owners, std::map<int, Grid>& grids, int& nodes, int most, bool any = false) const {
        struct Step { Addr at, parent; Scroll scroll; };
        Places places;
        auto frame = Where(m, f, root, places);
        if (!frame) return;
        if (any) frame = Rect{ 0, 0, static_cast<float>(f.width), static_cast<float>(f.height) };   // of an unknown window only what is in it counts
        std::vector<Step> queue{ { root, 0, {} } };
        std::unordered_set<Addr> been, items;
        for (size_t i = 0; i < queue.size() && static_cast<int>(been.size()) < most; ++i) {
            const Step step = queue[i];
            if (!Sane(step.at) || !been.insert(step.at).second) continue;
            const auto* e = Place(m, f, step.at, places, 0);
            if (!e || !e->first.Visible()) continue;
            const auto kids = Children(m, step.at);
            const Scroll scroll = Scrolled(m, f, kids, places);
            for (const Addr k : kids) queue.push_back({ k, step.at, scroll.content == k && scroll.content ? scroll : step.scroll });
            const Addr at = m.Ptr(step.at + o["ui_item"]);
            if (!at || items.count(at)) continue;
            Rect r = *Where(m, f, step.at, places);
            // Some tabs keep the item on a small child of the cell.
            if (const auto up = step.parent ? Where(m, f, step.parent, places) : std::nullopt)
                if (up->w >= 20 && up->h >= 20 && ((up->w <= 160 * f.height / 1080 && up->h <= 256 * f.height / 1080) || (up->w <= 256 * f.height / 1080 && up->h <= 160 * f.height / 1080))) r = *up;
            const Rect cell{ r.x - frame->x, r.y - frame->y, r.w, r.h };
            if (any && (r.w > f.height / 4.0f || r.h > f.height / 3.0f)) continue;   // a picture, not a cell
            r.y -= step.scroll.shift;
            const float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
            if (r.w < 8 || r.h < 8 || cx < frame->x || cx > frame->Right()) continue;
            const bool seen = cy >= (std::max)(frame->y, step.scroll.content ? step.scroll.top : 0.0f) && cy <= (step.scroll.content ? step.scroll.bottom : frame->Bottom());
            if (!seen && !step.scroll.content) continue;
            const auto item = Read(m, at);
            if (!item) continue;
            items.insert(at);
            const auto own = owners.find(at);
            Grid& g = grids[own != owners.end() ? own->second : id];
            g.id = own != owners.end() ? own->second : id;
            if (!seen) { g.tiles.push_back({ *item, {}, cell }); continue; }
            if (g.rect.w <= 0) g.rect = r;
            else { const float right = (std::max)(g.rect.Right(), r.Right()), bottom = (std::max)(g.rect.Bottom(), r.Bottom()); g.rect.x = (std::min)(g.rect.x, r.x); g.rect.y = (std::min)(g.rect.y, r.y); g.rect.w = right - g.rect.x; g.rect.h = bottom - g.rect.y; }
            g.tiles.push_back({ *item, r, cell });
        }
        nodes += static_cast<int>(been.size());
    }
    // The backpack (1) and the item on the cursor (13). A list that is not all there is left out: an item that could
    // not be read must not look like one that is gone.
    // The tabs of the stash the game has loaded, shown or not, and those for sale: their numbers come after all fixed ones.
    std::vector<Bag> StashTabs(const Memory& m, const Frame& f) const {
        struct Row { int32_t id, pad; Addr first, second; };
        std::vector<Bag> out;
        const auto players = m.Vector<Addr>(m.Ptr(f.areaAt + o["area_server"]) + o["server_players"], 64);
        if (players.empty() || !Sane(players[0])) return out;
        for (const Row& r : m.Vector<Row>(players[0] + o["player_inventories"], 4096)) {
            int box[2]{};
            if ((r.id >= 0 && (r.id < 165 || r.id > 9999)) || !Sane(r.first) || !m.Read(r.first + o["inventory_size"], box, sizeof(box)) || box[0] < 1 || box[1] < 1 || box[0] > 1000 || box[1] > 1000) continue;
            const auto entries = m.Vector<Addr>(r.first + o["inventory_items"], 4096);
            if (entries.size() != static_cast<size_t>(box[0]) * box[1]) continue;
            Bag b; b.id = r.id; b.at = r.first; b.w = box[0]; b.h = box[1];
            std::unordered_set<Addr> been;
            for (size_t i = 0; i < entries.size(); ++i)
                if (entries[i] && been.insert(entries[i]).second) if (const auto item = Read(m, m.Ptr(entries[i]))) { b.items.push_back(*item); b.cells.push_back(static_cast<int>(i)); }
            out.push_back(std::move(b));
        }
        return out;
    }
    // ---- Ritual ----
    // The display is found by its words, and its numbers by the words behind them. Looked for only while somebody asks.
    static std::string Plain(const std::string& text) {   // without the game's markup: <tag>{x} and [Key|shown]
        std::string out;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '<') { const size_t end = text.find('>', i); if (end != std::string::npos) { i = end; continue; } }
            if (text[i] == '[') { const size_t end = text.find(']', i), bar = text.find('|', i); if (end != std::string::npos && bar < end) { i = bar; continue; } }
            if (!std::strchr("{}[]<>\r", text[i])) out += static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
        }
        return out;
    }
    // The number right before `word`, 1,234 as 1234; -1: none.
    static int NumberBefore(const std::string& plain, const char* word) {
        size_t at = plain.find(word);
        if (at == std::string::npos) return -1;
        while (at && (plain[at - 1] == ' ' || plain[at - 1] == '\n')) --at;
        long long value = 0, unit = 1; int digits = 0;
        for (; at; --at) {
            const char c = plain[at - 1];
            if (c >= '0' && c <= '9') { value += (c - '0') * unit; unit *= 10; if (++digits > 8) return -1; }
            else if ((c != ',' && c != '.') || !digits || digits % 3 || at < 2 || plain[at - 2] < '0' || plain[at - 2] > '9') break;
        }
        return digits ? static_cast<int>(value) : -1;
    }
    static int TributeIn(const std::string& plain) {   // "5,515 Tribute", not what something costs or gives
        const size_t at = plain.find("tribute");
        const char after = at != std::string::npos && at + 7 < plain.size() ? plain[at + 7] : '\n';
        return after == '\n' || after == ' ' ? NumberBefore(plain, "tribute") : -1;
    }
    static int LeftIn(const std::string& plain) { const size_t at = plain.find("ritual"); return at != std::string::npos && plain.find("remaining", at) != std::string::npos ? NumberBefore(plain, "ritual") : -1; }
    // A text that is a number and nothing else, in any language's writing: 14142, 14,142, 14.142, 14 142; -1: it is not.
    static int OnlyNumber(const std::string& plain) {
        std::string s;
        for (size_t i = 0; i < plain.size(); ++i) {
            if (plain.compare(i, 2, "\xC2\xA0") == 0) { s += ' '; ++i; }
            else if (plain.compare(i, 3, "\xE2\x80\xAF") == 0 || plain.compare(i, 3, "\xE2\x80\x99") == 0) { s += ' '; i += 2; }
            else s += plain[i];
        }
        while (!s.empty() && (s.back() == ' ' || s.back() == '\n')) s.pop_back();
        s.erase(0, (std::min)(s.find_first_not_of(" \n"), s.size()));
        long long value = 0; int digits = 0, group = 0; char mark = 0;
        for (const char c : s) {
            if (c >= '0' && c <= '9') { value = value * 10 + (c - '0'); ++group; if (++digits > 8) return -1; continue; }
            if ((c != ',' && c != '.' && c != ' ' && c != '\'') || (mark && (c != mark || group != 3)) || group < 1 || group > 3) return -1;
            mark = c; group = 0;
        }
        return digits && (!mark || group == 3) ? static_cast<int>(value) : -1;
    }
    Ritual FindRitual(const Memory& m, const Frame& f) {
        const ULONGLONG now = GetTickCount64();
        if (now - m_ritualAsked > 3000 || f.town || f.hideout) { m_ritualTexts[0] = m_ritualTexts[1] = m_ritualMaybe = 0; m_ritualNext = 0; return {}; }
        const auto text = [&](Addr at) { std::string s = m.String(at + o["ui_text"], 256); return Plain(s.empty() ? m.String(at + o["ui_text_2"], 256) : s); };
        Ritual out;
        if (m_ritualTexts[0] && VisibleAll(m, m_ritualTexts[0])) out.tribute = m_ritualBare ? OnlyNumber(text(m_ritualTexts[0])) : TributeIn(text(m_ritualTexts[0]));
        if (m_ritualTexts[1] && VisibleAll(m, m_ritualTexts[1])) out.left = LeftIn(text(m_ritualTexts[1]));
        if ((out.tribute >= 0 && (out.left >= 0 || m_ritualBare)) || now < m_ritualNext) return out;
        m_ritualNext = now + 1500;
        out = {}; m_ritualTexts[0] = m_ritualTexts[1] = 0; m_ritualBare = false;
        struct Said { Addr at; std::string plain, way; };
        struct Step { Addr at; std::string way; bool other = false, named = false; };   // other: in a window with items; named: the game calls it something with "ritual"
        struct Bare { Addr at; int n; std::string way, id; bool other, named; };
        std::vector<Bare> bare;
        const auto windows = [&] {
            std::vector<Addr> out;
            if (f.controller == 1) return out;
            out = { m.Ptr(f.ui + o["root_left"]), m.Ptr(f.ui + o["root_right"]) };
            const auto kids = Children(m, f.ui);
            for (const char* name : { "path_ritual", "path_shop" }) if (const auto it = o.path.find(name); it != o.path.end() && !it->second.empty() && it->second[0] >= 0 && static_cast<size_t>(it->second[0]) < kids.size()) out.push_back(kids[it->second[0]]);
            return out;
        }();
        std::vector<Step> queue{ { f.ui, {} } };
        std::unordered_set<Addr> been;
        std::vector<Said> said;
        size_t looked = 0, longest = 0;
        for (size_t i = 0; i < queue.size() && looked < 20000; ++i) {
            Step step = queue[i];
            if (!Sane(step.at) || !been.insert(step.at).second || !Ui(m, step.at).Visible()) continue;
            ++looked;
            const std::string id = f.controller == 1 ? std::string() : Plain(m.String(step.at + o["ui_id"], 64));
            step.other |= std::find(windows.begin(), windows.end(), step.at) != windows.end();
            step.named |= id.find("ritual") != std::string::npos || id.find("tribute") != std::string::npos;
            std::string s = text(step.at);
            if (f.controller != 1 && s.size() < 24) if (const int n = OnlyNumber(s); n >= 0 && bare.size() < 500) bare.push_back({ step.at, n, step.way, id, step.other, step.named });
            if (s.size() < 120 && (s.find("tribute") != std::string::npos || s.find("ritual") != std::string::npos)) said.push_back({ step.at, std::move(s), step.way });
            int n = 0;
            const auto kids = m.Vector<Addr>(step.at + o["ui_children"], 1000000);   // all of them: some lists of the game grow past what Children takes, with the mouse the one the display is in
            longest = (std::max)(longest, kids.size());
            for (const Addr k : kids) queue.push_back({ k, step.way + ' ' + std::to_string(n++), step.other, step.named });
        }
        // The caption or the rituals left tell which display it is: the Favours window speaks of tribute, too.
        Places places;
        std::optional<Rect> here;
        for (const Said& t : said) if (const int n = LeftIn(t.plain); n >= 0) { out.left = n; m_ritualTexts[1] = t.at; here = Where(m, f, t.at, places); break; }
        for (const Said& t : said) if (!here && t.plain.find("ritual encounter") != std::string::npos) here = Where(m, f, t.at, places);
        float best = f.height * 0.15f;
        for (const Said& t : said) {
            const int n = TributeIn(t.plain);
            const auto there = n >= 0 && here ? Where(m, f, t.at, places) : std::nullopt;
            if (!there) continue;
            const float away = std::hypot(there->x + there->w / 2 - here->x - here->w / 2, there->y + there->h / 2 - here->y - here->h / 2);
            if (away < best) { best = away; out.tribute = n; m_ritualTexts[0] = t.at; }
        }
        // With a mouse the game shows the number alone, at the bottom of the screen. It is the only one of a thousand or more
        // there, in an area with an altar, that lies in no window with items and is not the character's life, mana or shield.
        // Taken is one that was seen rising, or that stood there alone for 10 seconds, never beside another in this area.
        // Once known by its place, less than a thousand counts, too.
        const Bare* found = nullptr; int could = 0; bool rising = false;
        if (m_ritualIn != f.area) { m_ritualIn = f.area; m_ritualMany = false; m_ritualLow.clear(); m_ritualOwn.clear(); m_ritualMaybe = 0; }
        if (out.tribute < 0 && f.controller != 1 && m_ritualHere && m_dropsArea == f.area) {
            std::vector<int> own(0x100);
            if (const auto parts = Parts(m, f.player); !parts.count("Life") || !m.Read(parts.at("Life"), own.data(), own.size() * sizeof(int))) own.clear();
            int sure = 0;
            for (const Bare& b : bare) {
                const auto at = b.other ? std::nullopt : Where(m, f, b.at, places);
                if (!at || at->y + at->h / 2 < f.height * 0.5f || at->y > f.height) continue;
                const float x = at->x + at->w / 2, y = at->y + at->h / 2;
                const bool known = b.way == m_ritualWay && std::hypot(x - m_ritualX, y - m_ritualY) < f.height * 0.05f;
                if (b.n >= 100 && std::find(own.begin(), own.end(), b.n) != own.end()) m_ritualOwn.insert(b.at);
                const int low = m_ritualLow.emplace(b.at, b.n).first->second;
                m_ritualLow[b.at] = (std::min)(low, b.n);
                if (!known && !b.named && (b.n < 1000 || m_ritualOwn.count(b.at))) continue;
                const int better = known || b.named ? 2 : b.n > low ? 1 : 0;
                if (better > sure) { sure = better; could = 0; }
                if (better != sure) { m_ritualMany = true; continue; }
                ++could; found = &b;
            }
            if (could > 1) m_ritualMany = true;
            if (could != 1 || (!sure && m_ritualMany)) found = nullptr;
            rising = sure > 0;
            if (!found || found->at != m_ritualMaybe || found->n != m_ritualMaybeN) { m_ritualSince = now; m_ritualMaybeN = found ? found->n : 0; }
            // Taken when it is still there at the next look: a number just passing by is none.
            if (found && m_ritualMaybe == found->at && now - m_ritualSince >= (rising ? 250u : 10000u)) {
                const auto at = Where(m, f, found->at, places);
                out.tribute = found->n; m_ritualTexts[0] = found->at; m_ritualBare = true; m_ritualWay = found->way;
                m_ritualX = at->x + at->w / 2; m_ritualY = at->y + at->h / 2;
            }
        }
        if (found && rising && out.tribute < 0) m_ritualNext = now + 300;
        m_ritualMaybe = found ? found->at : 0;
        if (!ritualReport.empty() && (!said.empty() || !bare.empty() || m_ritualTold.empty())) {   // nothing at all: said once, until there is something
            std::string s = "tribute " + std::to_string(out.tribute) + ", left " + std::to_string(out.left) + ", controller " + std::to_string(f.controller) + "\nlooked at " + std::to_string(looked) + ", longest list " + std::to_string(longest) + ", altar " + std::to_string(m_ritualHere) + ", numbers " + std::to_string(bare.size()) + ", could be it " + std::to_string(could) + ", screen " + std::to_string(static_cast<int>(f.width)) + "x" + std::to_string(static_cast<int>(f.height)) + "\n";
            for (const Said& t : said) {
                const auto at = Where(m, f, t.at, places);
                s += (t.at == m_ritualTexts[0] || t.at == m_ritualTexts[1] ? "* " : "  ") + (at ? std::to_string(static_cast<int>(at->x)) + ',' + std::to_string(static_cast<int>(at->y)) : std::string("-")) + " |" + t.way + " | " + t.plain + "\n";
            }
            for (const Bare& b : bare) {
                const auto at = Where(m, f, b.at, places);
                s += (b.at == m_ritualTexts[0] ? "* " : &b == found ? "? " : "  ") + (at ? std::to_string(static_cast<int>(at->x)) + ',' + std::to_string(static_cast<int>(at->y)) : std::string("-")) + " |" + b.way + " | " + std::to_string(b.n) + (b.id.empty() ? "" : " | " + b.id) + (b.other ? " | in a window" : "") + "\n";
            }
            if (s != m_ritualTold) { std::error_code ec; std::filesystem::create_directories(ritualReport.parent_path(), ec); std::ofstream(said.empty() && bare.empty() ? std::filesystem::path(ritualReport).replace_filename("ritual_report_none.txt") : ritualReport) << s; m_ritualTold = std::move(s); }
        }
        return out;
    }
    mutable std::atomic<ULONGLONG> m_ritualAsked{ 0 };
    ULONGLONG m_ritualNext = 0;
    Addr m_ritualTexts[2]{};   // the tribute, the rituals left
    Addr m_ritualMaybe = 0; bool m_ritualBare = false; std::string m_ritualWay; float m_ritualX = 0, m_ritualY = 0;   // the number alone, with a mouse: seen once; taken; where it was
    uint64_t m_ritualIn = 0; ULONGLONG m_ritualSince = 0; int m_ritualMaybeN = 0; bool m_ritualMany = false;   // in this area
    std::unordered_map<Addr, int> m_ritualLow; std::unordered_set<Addr> m_ritualOwn;   // the lowest each number was; those that were life, mana or shield
    std::string m_ritualTold;
    // With a controller every window with items looks alike, the Ritual shop like the stash: which of the two stands in this
    // area tells; when both or neither do, whether one of the items lies in a tab of the stash.
    bool IsStash(const Memory& m, const Frame& f, const Grid& window) const {
        if (m_dropsArea == f.area && m_stashHere != m_ritualHere) return m_stashHere;
        struct Row { int32_t id, pad; Addr first, second; };
        std::unordered_set<Addr> shown;
        for (const Tile& t : window.tiles) shown.insert(t.item.at);
        const auto players = m.Vector<Addr>(m.Ptr(f.areaAt + o["area_server"]) + o["server_players"], 64);
        if (players.empty() || !Sane(players[0])) return true;
        for (const Row& r : m.Vector<Row>(players[0] + o["player_inventories"], 4096)) {
            if ((r.id >= 0 && (r.id < 165 || r.id > 9999)) || !Sane(r.first)) continue;
            for (const Addr entry : m.Vector<Addr>(r.first + o["inventory_items"], 4096)) if (entry && shown.count(m.Ptr(entry))) return true;
        }
        return false;
    }
    bool m_stashHere = false, m_ritualHere = false;   // in this area, seen once
    std::shared_ptr<const std::vector<Bag>> m_tabs;   // read once a second while the stash is open
    std::chrono::steady_clock::time_point m_tabsAt{};
    void Carried(const Memory& m, const Frame& f, Seen& seen) {
        struct Row { int32_t id, pad; Addr first, second; };
        const auto players = m.Vector<Addr>(m.Ptr(f.areaAt + o["area_server"]) + o["server_players"], 64);
        if (players.empty() || !Sane(players[0])) return;
        for (const Row& r : m.Vector<Row>(players[0] + o["player_inventories"], 512)) {
            if ((r.id != 1 && r.id != 13) || !Sane(r.first)) continue;
            Bag b; b.id = r.id; b.at = r.first;
            int box[2]{};
            if (!m.Read(r.first + o["inventory_size"], box, sizeof(box)) || box[0] < 1 || box[1] < 1 || box[0] > 64 || box[1] > 64) continue;
            b.w = box[0]; b.h = box[1];
            const auto entries = m.Vector<Addr>(r.first + o["inventory_items"], 4096);
            if (entries.size() != static_cast<size_t>(b.w) * b.h) continue;
            std::unordered_set<Addr> been; bool whole = true;
            for (const Addr entry : entries) {
                if (!entry || !been.insert(entry).second) continue;   // an item fills several boxes
                const Addr at = m.Ptr(entry);
                if (const auto item = Read(m, at)) b.items.push_back(*item); else whole = false;
            }
            int& misses = m_unread[r.id];
            misses = whole ? 0 : misses + 1;
            if (whole || misses > 25) seen.bags.push_back(std::move(b));   // for seconds the same: an item of an unknown kind
        }
    }
    struct Known { uint32_t id = 0; int kind = 0; Addr look = 0, life = 0, box = 0; int rarity = 0, missed = 0; bool friendly = false; std::string path; uint64_t seen = 0; Monster last; };   // kind 1: a drop, 2: a monster
    // The drops and the living monsters, from the area's tree of entities.
    void Entities(const Memory& m, const Frame& f, Seen& seen) {
        if (m_dropsArea != f.area) { m_dropsArea = f.area; m_kinds.clear(); m_stations.clear(); m_stashHere = m_ritualHere = false; }
        const Addr head = m.Ptr(f.areaAt + o["area_entities"]);
        if (!head) return;
        struct Node { Addr left, parent, right; uint8_t color, nil; uint8_t pad[6]; uint32_t id, pad2; Addr entity; };
        static_assert(sizeof(Node) == 0x30);
        std::vector<Addr> open{ m.Ptr(head + 8) };
        std::unordered_set<Addr> been;
        while (!open.empty() && been.size() < 30000) {
            const Addr at = open.back(); open.pop_back();
            Node n{};
            if (!at || at == head || !been.insert(at).second || !m.Read(at, &n, sizeof(n)) || n.nil) continue;
            open.push_back(n.left); open.push_back(n.right);
            if (n.id >= 0x40000000 || !Sane(n.entity)) continue;
            Known& k = m_kinds[n.entity];
            if (k.id != n.id) { k = {}; k.id = n.id; k.path = Path(m, n.entity); k.kind = k.path.starts_with("Metadata/MiscellaneousObjects/WorldItem") ? 1 : k.path.starts_with("Metadata/Monsters/") ? 2 : k.path.starts_with("Metadata/MiscellaneousObjects/Expedition2/Expedition2Encounter") ? 3 : 0; if (k.path.empty()) k.id = ~0u; m_stashHere |= k.path.starts_with("Metadata/MiscellaneousObjects/Stash") || k.path.starts_with("Metadata/MiscellaneousObjects/GuildStash"); m_ritualHere |= k.path.starts_with("Metadata/Terrain/Leagues/Ritual/"); }
            if (!k.kind) continue;
            k.seen = seen.stamp;
            if (k.kind == 3) { if (const auto station = ReadStation(m, n.entity)) { m_stations[n.id] = *station; m_stations[n.id].id = n.id; } continue; }
            if (m.Get<uint8_t>(n.entity + o["entity_flags"], 1) & 1) continue;
            if (!k.look) {
                const auto parts = Parts(m, n.entity);
                const auto part = [&](const char* name) { const auto it = parts.find(name); return it == parts.end() ? Addr{ 0 } : it->second; };
                k.look = part("Render"); k.box = part("WorldItem"); k.life = part("Life");
                if (const Addr magic = part("ObjectMagicProperties")) k.rarity = std::clamp(m.Get<int>(magic + o["monster_rarity"]), 0, 3);
                if (const Addr place = part("Positioned")) k.friendly = (m.Get<uint8_t>(place + o["monster_reaction"]) & 0x7F) == 1;
            }
            float p[3]{};
            if (!k.look || !m.Read(k.look + o["render_position"], p, sizeof(p)) || !std::isfinite(p[0] + p[1] + p[2])) { k.look = 0; continue; }
            if (k.kind == 1) {
                Drop d; d.id = n.id; d.at = n.entity; d.inner = k.box ? m.Ptr(k.box + o["worlditem_item"]) : 0; d.x = p[0]; d.y = p[1]; d.z = p[2];
                if (d.inner) seen.drops.push_back(d);
                continue;
            }
            int total = 0, now = 0;
            if (!k.life || !m.Read(k.life + o["life_total"], &total, 4) || !m.Read(k.life + o["life_current"], &now, 4) || total <= 0 || total > 2000000000) continue;
            k.last = now > 0 ? Monster{ n.id, n.entity, k.rarity, k.friendly, p[0], p[1], p[2], k.path } : Monster{};
            k.missed = 0;
            if (now > 0) seen.monsters.push_back(k.last);   // a body stays in the area: it is no monster any more
        }
        // The tree changes while it is read, so an entity can be missed: gone is what two scans in a row do not find.
        for (auto it = m_kinds.begin(); it != m_kinds.end();) {
            if (it->second.seen == seen.stamp || !it->second.kind) { ++it; continue; }
            if (it->second.missed++ == 0) { if (it->second.last.at) seen.monsters.push_back(it->second.last); ++it; }
            else it = m_kinds.erase(it);
        }
        if (m_kinds.size() > 50000) m_kinds.clear();
        seen.entities = static_cast<int>(been.size());
        for (const auto& [id, station] : m_stations) seen.stations.push_back(station);   // also those far away by now
    }
    // A Runeshape station: what listens to the entity's states and names the entity as its owner.
    std::optional<Station> ReadStation(const Memory& m, Addr entity) const {
        const auto parts = Parts(m, entity);
        const auto machine = parts.find("StateMachine"), icon = parts.find("MinimapIcon");
        if (machine == parts.end()) return std::nullopt;
        for (const Addr node : m.Vector<Addr>(machine->second + o["machine_listeners"], 64)) {
            const Addr at = m.Ptr(node) - o["station_listener"];
            if (!Sane(at) || m.Ptr(at + o["station_owner"]) != entity) continue;
            Station s;
            s.holes = m.Get<int>(at + o["station_holes"]);
            if (s.holes < 1 || s.holes > 12) return std::nullopt;
            s.place = m.Get<int>(at + o["station_place"], -1);
            if (const Addr rune = m.Ptr(at + o["station_rune"])) s.rune = runes.Index(m.Wide(m.Ptr(rune), 32)); else s.plain = true;
            for (const int hole : m.Vector<int>(at + o["station_spread"], 16)) if (hole >= 0 && hole < s.holes) s.spread.push_back(hole);
            if (m.Get<uint8_t>(at + o["station_settled"]) == 1) s.fixed = m.Wide(m.Ptr(m.Ptr(at + o["station_recipe"])), 64);
            s.done = icon != parts.end() && m.Get<int>(icon->second + o["icon_done"]) != 0;
            return s;
        }
        return std::nullopt;
    }

    mutable std::mutex m_lock, m_namesLock;
    Ses m_session;
    Frame m_frame;
    std::shared_ptr<const Seen> m_seen = std::make_shared<Seen>();
    std::mutex m_copiedLock; std::set<std::string> m_copied;
    std::string m_problem;
    uint64_t m_stamp = 0;   // the worker's
    Addr m_playerLook = 0;   // the drawing thread's
    std::map<int, int> m_unread;
    uint64_t m_dropsArea = 0;
    std::unordered_map<Addr, Known> m_kinds;
    std::map<uint32_t, Station> m_stations;
    mutable std::unordered_map<Addr, std::string> m_names;
};
