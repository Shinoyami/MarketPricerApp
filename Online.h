// Online.h - gets the program's own next version from GitHub.
#pragma once
#include "../Plugins/MarketPricer/market/Http.h"
#include "../Plugins/MarketPricer/lib/nlohmann/json.hpp"
#include "Version.h"
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#pragma comment(lib, "bcrypt")

namespace Online {
namespace fs = std::filesystem;
inline constexpr const char* kRepo = "Shinoyami/MarketPricerApp";
inline constexpr const char* kFile = "MarketPricer.exe";
inline std::string Sha256(const std::string& data) {
    std::array<unsigned char, 32> out{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), static_cast<ULONG>(data.size()), out.data(), 32) != 0) return {};
    std::string s; for (const unsigned char c : out) { s += "0123456789abcdef"[c >> 4]; s += "0123456789abcdef"[c & 15]; }
    return s;
}
inline std::string ReadAll(const fs::path& p) { std::ifstream f(p, std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
inline bool WriteAll(const fs::path& p, const std::string& data) {
    std::error_code ec; fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc); f.write(data.data(), static_cast<std::streamsize>(data.size())); f.close();
    return !f.fail();
}
inline std::array<int, 3> Number(const std::string& v) { std::array<int, 3> n{}; std::sscanf(v.c_str(), v.starts_with('v') ? "v%d.%d.%d" : "%d.%d.%d", &n[0], &n[1], &n[2]); return n; }

class Updater {
public:
    struct Status { std::string found, problem; bool busy = false, ready = false, checked = false; };
    explicit Updater(fs::path folder, bool automatic) : m_folder(std::move(folder)), automatic(automatic), m_thread([this] { Run(); }) {}
    ~Updater() { SetEvent(m_stop); m_thread.join(); CloseHandle(m_stop); CloseHandle(m_wake); }
    Status Get() const { const std::lock_guard l(m_lock); return m_now; }
    void Check() { SetEvent(m_wake); }
    void Download() { m_want = true; SetEvent(m_wake); }
    fs::path File() const { return m_folder / "MarketPricer.exe"; }
    // The same version is put in place by itself only once: a release with a wrong number must not restart the program for ever.
    bool Tried() const { return ReadAll(m_folder / "tried.txt") == Get().found; }
    void Try() const { WriteAll(m_folder / "tried.txt", Get().found); }
private:
    template <class F> void Set(F f) { const std::lock_guard l(m_lock); f(m_now); }
    void Run() {
        const HANDLE both[] = { m_stop, m_wake };
        std::string problem;
        do {
            Set([](Status& s) { s.busy = true; });
            problem = Look();
            Set([&](Status& s) { s.busy = false; s.checked = true; s.problem = problem; });
        } while (WaitForMultipleObjects(2, both, FALSE, (problem.empty() ? 120 : 5) * 60 * 1000) != WAIT_OBJECT_0);
    }
    static bool Plain(const std::string& tag) { return !tag.empty() && tag.size() <= 20 && std::all_of(tag.begin(), tag.end(), [](unsigned char c) { return std::isalnum(c) || c == '.'; }); }
    // From GitHub's ordinary pages: the newest version is where "latest" leads to, and the list of its files has their hashes. The interface for programs (api.github.com) answers an internet address only 60 times an hour, whatever program asks.
    static std::string TagIn(const std::string& page) {   // it says it in a few words of JSON, or it is the page itself
        const auto j = nlohmann::json::parse(page, nullptr, false); std::string tag; if (j.is_object() && j.contains("tag_name") && j["tag_name"].is_string()) tag = j["tag_name"];
        else if (const std::string part = std::string("/") + kRepo + "/releases/tag/"; page.find(part) != page.npos) { tag = page.substr(page.find(part) + part.size(), 40); tag = tag.substr(0, tag.find_first_of("\"'?#&<")); } return Plain(tag) ? tag : "";
    }
    static std::string Newest(HANDLE stop) { const auto a = Market::Http(L"github.com", stop).Ask(std::string("/") + kRepo + "/releases/latest"); return a.ok && a.status == 200 ? TagIn(a.body) : ""; }
    static std::string HashIn(const std::string& page, const std::string& tag) {   // of the program in the list of that version's files
        const std::string file = std::string("/") + kRepo + "/releases/download/"; const size_t at = page.find(file + tag + "/" + kFile + "\""); if (at == page.npos) return {}; const size_t next = page.find(file, at + file.size()), h = page.find("sha256:", at); if (h == page.npos || h > next) return {};
        const std::string d = page.substr(h + 7, 64); return d.size() == 64 && d.find_first_not_of("0123456789abcdef") == d.npos ? d : "";
    }
    static std::string HashOf(HANDLE stop, const std::string& tag) { const auto a = Market::Http(L"github.com", stop).Ask(std::string("/") + kRepo + "/releases/expanded_assets/" + tag); return a.ok && a.status == 200 ? HashIn(a.body, tag) : ""; }
    std::string Look() {
        std::string tag = Newest(m_stop), hash; if (!tag.empty() && Number(tag) > Number(VERSION)) hash = HashOf(m_stop, tag);
        if (tag.empty() || (hash.empty() && Number(tag) > Number(VERSION))) {   // the pages did not tell it
            const auto a = Market::Http(L"api.github.com", m_stop).Ask(std::string("/repos/") + kRepo + "/releases/latest");
            if (a.ok && (a.status == 403 || a.status == 429)) return "GitHub is busy, it is tried again later";
            if (!a.ok || a.status != 200) return a.ok ? "GitHub answered with " + std::to_string(a.status) : std::string("GitHub could not be reached");
            const auto j = nlohmann::json::parse(a.body, nullptr, false);
            if (!j.is_object() || !j.contains("tag_name") || !j["tag_name"].is_string() || !j.contains("assets")) return "GitHub's answer was not understood";
            tag = j["tag_name"]; hash.clear(); if (!Plain(tag)) return "GitHub's answer was not understood";
            for (const auto& f : j["assets"]) if (f.value("name", "") == kFile && f.contains("digest") && f["digest"].is_string()) hash = f["digest"].get<std::string>();
            hash = hash.starts_with("sha256:") ? hash.substr(7) : "";
        }
        if (Number(tag) <= Number(VERSION)) { Set([](Status& s) { s.found.clear(); s.ready = false; }); return {}; }
        if (hash.empty()) return {};   // the release is still being put up
        Set([&](Status& s) { if (s.found != tag) s.ready = false; s.found = tag; });
        if (Get().ready || !(automatic || m_want)) return {};
        if (Sha256(ReadAll(File())) != hash) {
            Market::Answer b;
            for (int turn = 0; turn < 3 && !(b.ok && b.status == 200) && WaitForSingleObject(m_stop, turn * 1000) == WAIT_TIMEOUT; ++turn) b = Market::Http(L"github.com", m_stop).Ask(std::string("/") + kRepo + "/releases/download/" + tag + "/MarketPricer.exe");
            if (!b.ok || b.status != 200 || Sha256(b.body) != hash) return "The new version could not be downloaded";
            if (!WriteAll(File(), b.body)) return "The new version could not be saved";
        }
        Set([](Status& s) { s.ready = true; });
        return {};
    }
    fs::path m_folder;
    mutable std::mutex m_lock; Status m_now;
    HANDLE m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr), m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<bool> m_want{ false };
public:
    std::atomic<bool> automatic;
private:
    std::thread m_thread;   // last: it uses all of the above
};
// Puts the new program where the running one is; that one is removed at the next start.
inline bool Replace(const fs::path& own, const fs::path& next) {
    fs::path old = own; old += L".old"; std::error_code ec;
    fs::remove(old, ec);
    if (!MoveFileExW(own.c_str(), old.c_str(), 0)) return false;
    if (CopyFileW(next.c_str(), own.c_str(), TRUE)) return true;
    fs::remove(own, ec); MoveFileExW(old.c_str(), own.c_str(), 0);
    return false;
}
}
