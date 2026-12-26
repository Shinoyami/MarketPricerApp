// The price list: poe.ninja's, once an hour, kept in a file so that a restart asks nothing again.
#pragma once
#include "../Plugins/MarketPricer/market/Http.h"
#include "../Plugins/MarketPricer/lib/nlohmann/json.hpp"
#include "Texts.h"
#include <atomic>
#include <chrono>
#include <ctime>
#include <thread>

struct Price { double chaos = 0; std::string name, category; };

class Prices {
public:
    explicit Prices(std::filesystem::path file) : m_file(std::move(file)), m_stop(CreateEventW(nullptr, TRUE, FALSE, nullptr)), m_wake(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
        ForgetOldIcons();
        m_thread = std::thread([this] { Run(); });
    }
    ~Prices() { SetEvent(m_stop); m_thread.join(); CloseHandle(m_stop); CloseHandle(m_wake); }

    void SetLeague(const std::string& league) { const std::lock_guard lock(m_lock); if (league != m_wanted) { m_wanted = league; SetEvent(m_wake); } }
    void Refresh() { m_now = true; SetEvent(m_wake); }
    bool Find(const std::string& name, Price& out) const {
        const std::lock_guard lock(m_lock);
        const auto it = m_prices.find(Texts::Lower(name));
        if (it == m_prices.end()) return false;
        out = it->second;
        return true;
    }
    struct Status { size_t count = 0; double divine = 0, exalted = 0; std::string league, problem; int64_t at = 0; uint64_t revision = 0; bool busy = false; };
    Status Get() const { const std::lock_guard lock(m_lock); Status s = m_status; s.count = m_prices.size(); return s; }

private:
    using json = nlohmann::json;
    using Map = std::unordered_map<std::string, Price>;
    static std::string Escape(const std::string& s) {
        std::string out; char hex[4];
        for (const unsigned char c : s) { if (std::isalnum(c) || c == '-' || c == '_' || c == '.') out += static_cast<char>(c); else { std::snprintf(hex, sizeof(hex), "%%%02X", c); out += hex; } }
        return out;
    }
    void Problem(const std::string& what) { const std::lock_guard lock(m_lock); m_status.problem = what; }
    bool Pause(DWORD ms) const { return WaitForSingleObject(m_stop, ms) == WAIT_TIMEOUT; }

    void Publish(Map prices, double divine, double exalted, const std::string& league, int64_t at) {
        const std::lock_guard lock(m_lock);
        m_prices = std::move(prices);
        m_status.divine = divine; m_status.exalted = exalted; m_status.league = league; m_status.at = at; ++m_status.revision;
        m_status.problem.clear();
    }
    void Load() {
        try {
            std::ifstream f(m_file, std::ios::binary);
            if (!f) return;
            const json j = json::parse(f);
            Map prices;
            for (const auto& [key, p] : j.at("prices").items()) prices[key] = { p.at(0).get<double>(), p.at(1).get<std::string>(), p.at(2).get<std::string>() };
            Publish(std::move(prices), j.at("divine"), j.at("exalted"), j.at("league"), j.at("at"));
        } catch (const std::exception&) {}
    }
    void Save() const {
        json j;
        {
            const std::lock_guard lock(m_lock);
            j = { { "divine", m_status.divine }, { "exalted", m_status.exalted }, { "league", m_status.league }, { "at", m_status.at }, { "prices", json::object() } };
            for (const auto& [key, p] : m_prices) j["prices"][key] = { p.chaos, p.name, p.category };
        }
        std::error_code ec;
        std::filesystem::create_directories(m_file.parent_path(), ec);
        std::ofstream(m_file, std::ios::binary) << j.dump();
    }
    void Run() {
        Load();
        int failures = 0;
        for (;;) {
            Icons();
            std::string league;
            { const std::lock_guard lock(m_lock); league = m_wanted; m_status.busy = true; }
            const Status have = Get();
            const bool due = m_now.exchange(false) || !have.count || std::time(nullptr) - have.at > 3600 || (!league.empty() && league != have.league);
            const bool ok = !due || Fetch(league);
            failures = ok ? 0 : (std::min)(failures + 1, 6);
            { const std::lock_guard lock(m_lock); m_status.busy = false; }
            const HANDLE both[] = { m_stop, m_wake };
            if (WaitForMultipleObjects(2, both, FALSE, ok ? 60000 : 60000u << failures) == WAIT_OBJECT_0) return;
        }
    }
    // The three currencies' pictures, once, from the game's own server. The plugin draws them next to prices.
    // The addresses are the trade site's own for Path of Exile 2; without the long part the server gives the first game's art.
    static constexpr const char* kArt = "poe2 1";   // another word here: the pictures are fetched anew
    static constexpr std::pair<const char*, const char*> kIcons[] = {
        { "Divine Orb.png", "WzI1LDE0LHsiZiI6IjJESXRlbXMvQ3VycmVuY3kvQ3VycmVuY3lNb2RWYWx1ZXMiLCJzY2FsZSI6MSwicmVhbG0iOiJwb2UyIn1d/2986e220b3/CurrencyModValues.png" },
        { "Exalted Orb.png", "WzI1LDE0LHsiZiI6IjJESXRlbXMvQ3VycmVuY3kvQ3VycmVuY3lBZGRNb2RUb1JhcmUiLCJzY2FsZSI6MSwicmVhbG0iOiJwb2UyIn1d/ad7c366789/CurrencyAddModToRare.png" },
        { "Chaos Orb.png", "WzI1LDE0LHsiZiI6IjJESXRlbXMvQ3VycmVuY3kvQ3VycmVuY3lSZXJvbGxSYXJlIiwic2NhbGUiOjEsInJlYWxtIjoicG9lMiJ9XQ/c0ca392a78/CurrencyRerollRare.png" } };
    std::filesystem::path IconFolder() const { return m_file.parent_path().parent_path() / "Plugins" / "MarketPricer" / "currency"; }
    void ForgetOldIcons() {   // before the plugin loads them
        const auto folder = IconFolder(), mark = folder / "art.txt";
        std::string have;
        if (std::ifstream f(mark, std::ios::binary); f) std::getline(f, have);
        if (have == kArt) return;
        std::error_code ec;
        for (const auto& [name, art] : kIcons) std::filesystem::remove(folder / name, ec);
        std::filesystem::create_directories(folder, ec);
        std::ofstream(mark, std::ios::binary) << kArt;
    }
    void Icons() {
        const auto folder = IconFolder();
        std::error_code ec;
        std::unique_ptr<Market::Http> http;
        for (const auto& [name, art] : kIcons) {
            if (std::filesystem::exists(folder / name, ec)) continue;
            if (!http) http = std::make_unique<Market::Http>(L"web.poecdn.com", m_stop);
            const Market::Answer a = http->Ask(std::string("/gen/image/") + art);
            if (a.status != 200 || !a.body.starts_with("\x89PNG")) return;   // letters until then
            std::filesystem::create_directories(folder, ec);
            const auto fresh = folder / (std::string(name) + ".new");
            { std::ofstream f(fresh, std::ios::binary); f.write(a.body.data(), static_cast<std::streamsize>(a.body.size())); if (!f) return; }
            std::filesystem::rename(fresh, folder / name, ec);
        }
    }
    bool Fetch(std::string league) {
        Market::Http http(L"poe.ninja", m_stop);
        try {
            if (league.empty()) {   // the current softcore league
                const Market::Answer a = http.Ask("/poe2/api/data/index-state");
                if (a.status != 200) { Problem("poe.ninja does not answer (" + std::to_string(a.status) + ")"); return false; }
                const json all = json::parse(a.body);
                for (const json& l : all.at("economyLeagues")) if (!l.value("hardcore", false)) { league = l.at("name").get<std::string>(); break; }
                if (league.empty()) { Problem("poe.ninja names no league"); return false; }
            }
            static constexpr std::pair<const char*, const char*> lists[] = {
                { "Currency", "currency" }, { "Ritual", "ritual" }, { "Runes", "runes" }, { "Idols", "idol" }, { "Essences", "essences" }, { "Fragments", "fragments" },
                { "Abyss", "abyss" }, { "Breach", "breach" }, { "Delirium", "delirium" }, { "Expedition", "expedition" }, { "Ultimatum", "ultimatum" }, { "UncutGems", "uncutgems" },
                { "Forgemarks", "currency" }, { "Verisium", "currency" }, { "LineageSupportGems", "gems" }, { "SoulCores", "ultimatum" },
                { "UniqueArmours", "armour" }, { "UniqueAccessories", "accessory" }, { "UniqueCharms", "flask" }, { "UniqueWeapons", "weapon" },
                { "UniqueJewels", "jewel" }, { "UniqueFlasks", "flask" }, { "UniqueTablets", "map" }, { "UniqueSanctumRelics", "sanctum" } };
            Map prices; double divine = 0, exalted = 0; int missed = 0;
            for (const auto& [type, category] : lists) {
                const bool unique = std::string_view(type).starts_with("Unique");
                const Market::Answer a = http.Ask(std::string("/poe2/api/economy/") + (unique ? "stash/current/item" : "exchange/current") + "/overview?league=" + Escape(league) + "&type=" + type);
                if (WaitForSingleObject(m_stop, 0) == WAIT_OBJECT_0) return false;
                const json j = a.status == 200 ? json::parse(a.body, nullptr, false) : json();
                if (!j.is_object() || !Add(j, category, unique, prices, divine, exalted)) {
                    if (std::string_view(type) == "Currency") { Problem("poe.ninja has no prices for " + league + " (" + std::to_string(a.status) + ")"); return false; }   // the rates
                    ++missed;
                } else if (Get().count < prices.size()) Publish(prices, divine, exalted, league, std::time(nullptr));   // the first time: as they come
                if (!Pause(300)) return false;
            }
            Publish(std::move(prices), divine, exalted, league, std::time(nullptr));
            if (missed > 6) Problem(std::to_string(missed) + " of the lists could not be loaded");
            Save();
            return true;
        } catch (const std::exception& e) { Problem(e.what()); return false; }
    }
    static bool Add(const json& j, const char* category, bool unique, Map& prices, double& divine, double& exalted) {
        const json& core = j.at("core");
        const std::string primary = core.value("primary", "divine");
        const json& rates = core.at("rates");
        // What one of the list's own currency is in chaos.
        const double unit = primary == "chaos" ? 1.0 : rates.value("chaos", 0.0);
        if (unit <= 0) return false;
        if (!divine) {
            divine = primary == "divine" ? unit : rates.value("divine", 0.0) > 0 ? unit / rates.value("divine", 0.0) : 0;
            exalted = primary == "exalted" ? unit : rates.value("exalted", 0.0) > 0 ? unit / rates.value("exalted", 0.0) : 0;
            if (divine <= 0 || exalted <= 0) { divine = 0; return false; }
            prices["divine orb"] = { divine, "Divine Orb", "currency" };
            prices["exalted orb"] = { exalted, "Exalted Orb", "currency" };
            prices["chaos orb"] = { 1.0, "Chaos Orb", "currency" };
        }
        std::unordered_map<std::string, std::string> names;
        if (j.contains("items")) for (const json& i : j.at("items")) if (i.contains("id") && i.contains("name")) names[i["id"].dump()] = i["name"].get<std::string>();
        std::unordered_map<std::string, bool> plain;   // a unique item's price without corruption counts, if there is one
        for (const json& l : j.at("lines")) {
            const double value = l.contains("primaryValue") && l["primaryValue"].is_number() ? l["primaryValue"].get<double>() * unit : 0;
            const std::string name = unique ? l.value("name", "") : l.contains("id") && names.count(l["id"].dump()) ? names[l["id"].dump()] : "";
            if (name.empty() || !(value > 0)) continue;
            const std::string key = Texts::Lower(name);
            if (!unique) { prices.try_emplace(key, Price{ value, name, category }); continue; }
            const bool clean = !l.value("corrupted", false);
            const auto it = prices.find(key);
            if (it == prices.end() || (clean && !plain[key]) || (clean == plain[key] && value < it->second.chaos)) { prices[key] = { value, name, category }; plain[key] = clean; }
        }
        return true;
    }

    std::filesystem::path m_file;
    HANDLE m_stop, m_wake;
    mutable std::mutex m_lock;
    Map m_prices;
    Status m_status;
    std::string m_wanted;
    std::atomic<bool> m_now{ false };
    std::thread m_thread;
};
