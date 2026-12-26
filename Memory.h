// Reads the game's memory. Read only: the process is opened without any right to write.
#pragma once
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using Addr = uintptr_t;
inline bool Sane(Addr a) { return a >= 0x10000 && a < 0x7FFFFFFFFFFFull; }

class Memory {
public:
    ~Memory() { Close(); }
    bool Open(DWORD pid) {
        Close();
        m_process = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
        if (!m_process) return false;
        HMODULE first = nullptr; DWORD need = 0; MODULEINFO info{};
        if (!EnumProcessModules(m_process, &first, sizeof(first), &need) || !GetModuleInformation(m_process, first, &info, sizeof(info))) { Close(); return false; }
        m_base = reinterpret_cast<Addr>(info.lpBaseOfDll); m_size = info.SizeOfImage; m_pid = pid;
        return true;
    }
    void Close() { if (m_process) CloseHandle(m_process); m_process = nullptr; m_pid = 0; }
    bool Alive() const { DWORD code = 0; return m_process && GetExitCodeProcess(m_process, &code) && code == STILL_ACTIVE; }
    DWORD Pid() const { return m_pid; }
    Addr Base() const { return m_base; }
    size_t Size() const { return m_size; }

    bool Read(Addr at, void* to, size_t size) const {
        SIZE_T got = 0;
        return m_process && Sane(at) && ReadProcessMemory(m_process, reinterpret_cast<const void*>(at), to, size, &got) && got == size;
    }
    template <class T> T Get(Addr at, T none = {}) const { T v{}; return Read(at, &v, sizeof(v)) ? v : none; }
    Addr Ptr(Addr at) const { const Addr p = Get<Addr>(at); return Sane(p) ? p : 0; }

    // A std::vector's elements. Nothing when it is no vector, or longer than `most`.
    template <class T> std::vector<T> Vector(Addr at, size_t most) const {
        struct { Addr first, last, end; } v{};
        std::vector<T> out;
        if (!Read(at, &v, sizeof(v)) || !Sane(v.first) || v.last <= v.first || v.end < v.last || (v.last - v.first) % sizeof(T) || (v.last - v.first) / sizeof(T) > most) return out;
        out.resize((v.last - v.first) / sizeof(T));
        if (!Read(v.first, out.data(), out.size() * sizeof(T))) out.clear();
        return out;
    }
    // A std::wstring as UTF-8.
    std::string String(Addr at, size_t most = 512) const {
        struct { Addr buffer, rest; uint64_t length, capacity; } s{};
        if (!Read(at, &s, sizeof(s)) || !s.length || s.length > most || s.capacity < s.length || s.capacity > 0x100000) return {};
        std::wstring w(static_cast<size_t>(s.length), L'\0');
        if (!Read(s.capacity < 8 ? at : s.buffer, w.data(), w.size() * 2)) return {};
        return Utf8(w.substr(0, w.find(L'\0')));
    }
    // A text that ends with a zero.
    std::string Wide(Addr at, size_t most = 128) const {
        std::wstring w(most, L'\0');
        size_t n = most;
        while (n && !Read(at, w.data(), n * 2)) n /= 2;   // may lie at the end of a page
        w.resize(n);
        const size_t end = w.find(L'\0');
        return end == std::wstring::npos ? std::string() : Utf8(w.substr(0, end));
    }
    std::string Narrow(Addr at, size_t most = 64) const {
        std::string s(most, '\0');
        size_t n = most;
        while (n && !Read(at, s.data(), n)) n /= 2;
        s.resize(n);
        const size_t end = s.find('\0');
        return end == std::string::npos ? std::string() : s.substr(0, end);
    }
    static std::string Utf8(const std::wstring& w) {
        for (const wchar_t c : w) if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') return {};   // no text
        std::string s(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), static_cast<int>(s.size()), nullptr, nullptr);
        return s;
    }

    // The program's code, once per game start: the places below are looked for in it.
    struct Block { Addr at; std::vector<uint8_t> bytes; };
    std::vector<Block> Code() const {
        std::vector<Block> out;
        const auto dos = Get<IMAGE_DOS_HEADER>(m_base);
        const auto nt = Get<IMAGE_NT_HEADERS64>(m_base + dos.e_lfanew);
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || nt.Signature != IMAGE_NT_SIGNATURE) return out;
        for (int i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
            const auto s = Get<IMAGE_SECTION_HEADER>(m_base + dos.e_lfanew + sizeof(nt) + i * sizeof(IMAGE_SECTION_HEADER));
            if (!(s.Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            Block b{ m_base + s.VirtualAddress, std::vector<uint8_t>(s.Misc.VirtualSize) };
            for (size_t done = 0; done < b.bytes.size(); done += 0x10000) Read(b.at + done, b.bytes.data() + done, (std::min)(b.bytes.size() - done, size_t{ 0x10000 }));
            out.push_back(std::move(b));
        }
        return out;
    }
    // "48 39 2D ^ ?? ?? ?? ?? 0F": the address the four bytes after ^ point to, 0 when the text is not found.
    static Addr Find(const std::vector<Block>& code, std::string_view text) {
        std::vector<int> want; size_t mark = 0;
        for (size_t i = 0; i < text.size();) {
            if (text[i] == ' ') { ++i; continue; }
            if (text[i] == '^') { mark = want.size(); ++i; continue; }
            want.push_back(text[i] == '?' ? -1 : std::stoi(std::string(text.substr(i, 2)), nullptr, 16));
            i += 2;
        }
        size_t key = 0;
        while (key < want.size() && want[key] < 0) ++key;
        for (const Block& b : code) {
            if (b.bytes.size() < want.size()) continue;
            const uint8_t* p = b.bytes.data() + key; const uint8_t* const end = b.bytes.data() + b.bytes.size() - want.size() + key + 1;
            while ((p = static_cast<const uint8_t*>(std::memchr(p, want[key], static_cast<size_t>(end - p)))) != nullptr) {
                const uint8_t* q = p - key;
                size_t i = 0;
                while (i < want.size() && (want[i] < 0 || q[i] == want[i])) ++i;
                if (i == want.size()) { int32_t rel; std::memcpy(&rel, q + mark, 4); return b.at + (q - b.bytes.data()) + mark + 4 + rel; }
                if (++p >= end) break;
            }
        }
        return 0;
    }

private:
    HANDLE m_process = nullptr;
    DWORD m_pid = 0;
    Addr m_base = 0;
    size_t m_size = 0;
};
