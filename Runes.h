// The Runeshape stations: which rewards a station offers, by the runes it holds and the area's level.
#pragma once
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

struct Station {
    uint32_t id = 0;
    int holes = 0, rune = -1, place = -1;   // the rune it comes with and the hole that one is in; -1: none
    bool plain = false, done = false;       // plain: comes without a rune
    std::vector<int> spread;                // the holes whose runes go on to the next monsters
    std::string fixed;                      // the only recipe left, once that is settled
};

class Runes {
public:
    struct Recipe { std::string id, name; int low = 0, high = 0, count = 1; std::vector<int> runes; };
    void Load(const std::filesystem::path& file) {
        std::ifstream f(file);
        for (std::string line; std::getline(f, line);) {
            std::vector<std::string> v; std::istringstream s(line);
            for (std::string one; std::getline(s, one, '\t');) v.push_back(one);
            const auto number = [&](size_t i) { return std::atoi(v[i].c_str()); };
            if (v.size() > 1 && v[0] == "runes") m_names.assign(v.begin() + 1, v.end());
            else if (v.size() == 5 && v[0] == "part") m_parts[{ number(1), number(2), number(3) }] = number(4);
            else if (v.size() == 7 && v[0] == "recipe") {
                Recipe r{ v[1], v[6], number(2), number(3), number(4), {} };
                std::istringstream runes(v[5]); for (std::string one; std::getline(runes, one, ',');) r.runes.push_back(std::atoi(one.c_str()));
                m_recipes.push_back(std::move(r));
            }
        }
    }
    int Index(const std::string& name) const { const auto it = std::find(m_names.begin(), m_names.end(), name); return it == m_names.end() ? -1 : static_cast<int>(it - m_names.begin()); }
    std::string Name(int i) const { return i >= 0 && static_cast<size_t>(i) < m_names.size() ? m_names[i] : std::string(); }
    std::vector<const Recipe*> Offers(const Station& s, int level) const {
        std::vector<const Recipe*> out;
        if (!s.fixed.empty()) for (const Recipe& r : m_recipes) if (r.id == s.fixed) return { &r };
        if (!s.plain && s.rune < 0) return out;   // its rune could not be read
        for (const Recipe& r : m_recipes) {
            const int size = static_cast<int>(r.runes.size());
            if (size > s.holes || (level > 0 && (level < r.low || level > r.high))) continue;
            if (!s.plain) {
                if (s.place < 0 || s.place >= size || r.runes[s.place] != s.rune) continue;
                if (size < s.holes) { const auto it = m_parts.find({ s.rune, s.place + 1, size }); if (it == m_parts.end() || (level > 0 && level < it->second)) continue; }
            }
            out.push_back(&r);
        }
        return out;
    }
private:
    std::vector<std::string> m_names;
    std::map<std::tuple<int, int, int>, int> m_parts;   // rune, place from 1, size: from this level on
    std::vector<Recipe> m_recipes;
};
