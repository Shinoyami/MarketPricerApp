// The game's names and modifier texts, made by make_data.py: items.txt, uniques.txt, mods.txt.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct ItemType { std::string name; int level = 0; std::array<int, 4> defences{}; };   // armour, evasion, energy shield, ward
struct ModLine { std::string stat, text; int first = -1, second = -1; };
struct ModType { int generation = 0, level = 0; std::vector<ModLine> lines; };

class Texts {
public:
    void Load(const std::filesystem::path& folder) {
        for (std::string line; const auto& f : Lines(folder / "items.txt", line)) if (f.size() >= 7) m_items[Lower(f[0])] = { f[1], Int(f[2]), { Int(f[3]), Int(f[4]), Int(f[5]), Int(f[6]) } };
        for (std::string line; const auto& f : Lines(folder / "uniques.txt", line)) if (f.size() >= 2) { if (f[0] != "=") m_uniques[Lower(f[0])] = f[1]; m_uniqueNames.insert(f[1]); }
        ModType* mod = nullptr;
        for (std::string line; const auto& f : Lines(folder / "mods.txt", line)) {
            if (f.size() >= 3 && f[0].starts_with('=')) { mod = &m_mods[f[0].substr(1)]; mod->generation = Int(f[1]); mod->level = Int(f[2]); }
            else if (mod && f.size() >= 4) { mod->lines.push_back({ f[0], f[3], Int(f[1]), Int(f[2]) }); }
        }
        for (const auto& [id, m] : m_mods) for (const ModLine& l : m.lines) { auto& all = m_byStat[l.stat]; if (all.size() < 8 && std::none_of(all.begin(), all.end(), [&](const ModLine* o) { return o->text == l.text; })) all.push_back(&l); }
    }
    size_t Items() const { return m_items.size(); }
    size_t Mods() const { return m_mods.size(); }
    const ItemType* Item(const std::string& path) const { const auto it = m_items.find(Lower(path)); return it == m_items.end() ? nullptr : &it->second; }
    const ModType* Mod(const std::string& id) const { const auto it = m_mods.find(id); return it == m_mods.end() ? nullptr : &it->second; }
    // An unidentified unique item by its picture, "" when unknown or shared.
    std::string Unique(const std::string& art) const { const auto it = m_uniques.find(Lower(art)); return it == m_uniques.end() ? std::string() : it->second; }

    // The game keeps the first name of a few that were renamed ("Infernoclasp" is shown as "Molten Tenet"): then its picture tells the right one.
    std::string UniqueName(const std::string& read, const std::string& art) const {
        if (!read.empty() && m_uniqueNames.count(read)) return read;
        const std::string name = Unique(art);
        return name.empty() ? read : name;
    }

    // The text of a modifier just read is remembered: one stat can have several texts.
    void Seen(const ModLine& line, float a, float b) {
        const std::lock_guard lock(m_lock);
        if (m_seen.size() > 20000) m_seen.clear();
        m_seen[SeenKey(line.stat, a, b)] = &line;
    }
    std::string Format(const std::string& stat, float a, float b) const {
        const ModLine* line = nullptr;
        {
            const std::lock_guard lock(m_lock);
            if (const auto it = m_seen.find(SeenKey(stat, a, b)); it != m_seen.end()) line = it->second;
        }
        if (!line) if (const auto it = m_byStat.find(stat); it != m_byStat.end()) {
            for (const ModLine* l : it->second) if (!line && (l->text.find(":-") != std::string::npos) == (a < 0)) line = l;   // "reduced" is the text of the negative values
            if (!line) line = it->second.front();
        }
        return line ? Fill(*line, a, b) : std::string();
    }
    static std::string Fill(const ModLine& l, float a, float b) {
        std::string out;
        for (size_t i = 0; i < l.text.size(); ++i) {
            const size_t colon = l.text[i] == '{' ? l.text.find(':', i) : std::string::npos, end = colon == std::string::npos ? colon : l.text.find('}', colon);
            if (end == std::string::npos) { out += l.text[i]; continue; }
            const int which = std::atoi(l.text.c_str() + i + 1);
            const double v = (which == l.first ? a : which == l.second ? b : 0.0) * std::atof(l.text.c_str() + colon + 1);
            char n[32];
            std::snprintf(n, sizeof(n), "%.2f", v);
            std::string s = n;
            while (s.back() == '0') s.pop_back();
            if (s.back() == '.') s.pop_back();
            if (s == "-0") s = "0";
            if (s[0] == '-' && !out.empty() && out.back() == '+') out.pop_back();
            out += s;
            i = end;
        }
        return out;
    }
    static std::string Lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }

private:
    static int Int(const std::string& s) { return std::atoi(s.c_str()); }
    static std::string SeenKey(const std::string& stat, float a, float b) { return stat + '|' + std::to_string(a) + '|' + std::to_string(b); }
    static std::vector<std::vector<std::string>> Lines(const std::filesystem::path& file, std::string& line) {
        std::vector<std::vector<std::string>> out;
        std::ifstream f(file, std::ios::binary);
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto& row = out.emplace_back();
            for (size_t at = 0, tab; ; at = tab + 1) { tab = line.find('\t', at); row.push_back(line.substr(at, tab - at)); if (tab == std::string::npos) break; }
        }
        return out;
    }
    std::unordered_map<std::string, ItemType> m_items;
    std::unordered_map<std::string, std::string> m_uniques;
    std::set<std::string> m_uniqueNames;
    std::unordered_map<std::string, ModType> m_mods;
    std::unordered_map<std::string, std::vector<const ModLine*>> m_byStat;
    mutable std::mutex m_lock;
    std::unordered_map<std::string, const ModLine*> m_seen;
};
