// Look.h - the program's look: colours, fonts and the few controls ImGui does not have.
#pragma once
#include "imgui/imgui.h"
#include <algorithm>
#include <string>

namespace Look {
inline constexpr ImVec4 kBack{ .067f, .075f, .094f, .985f }, kSide{ .047f, .053f, .068f, 1 }, kCard{ .098f, .110f, .137f, 1 }, kLine{ 1, 1, 1, .07f };
inline constexpr ImVec4 kText{ .91f, .92f, .95f, 1 }, kDim{ .56f, .59f, .66f, 1 }, kGold{ .93f, .73f, .36f, 1 }, kGood{ .36f, .82f, .55f, 1 }, kBad{ .96f, .46f, .43f, 1 };
inline ImFont* bold = nullptr;
inline ImTextureID logo = 0;
inline constexpr const char *kHome = "\xef\x80\x95", *kPrices = "\xef\x80\xac", *kFarm = "\xef\x88\x81", *kClose = "\xef\x80\x8d", *kDot = "\xef\x84\x91", *kCheck = "\xef\x81\x98",
    *kWait = "\xef\x80\x97", *kGame = "\xef\x84\x9b", *kLearn = "\xef\x86\x9d", *kKeys = "\xef\x84\x9c", *kAgain = "\xef\x80\xa1", *kGet = "\xef\x80\x99", *kExit = "\xef\x80\x91";

inline ImVec4 Fade(ImVec4 c, float a) { c.w *= a; return c; }
inline void Apply() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 12; s.ChildRounding = 10; s.FrameRounding = 6; s.PopupRounding = 8; s.GrabRounding = 6; s.TabRounding = 6; s.ScrollbarRounding = 8;
    s.WindowPadding = { 14, 12 }; s.FramePadding = { 10, 5 }; s.ItemSpacing = { 9, 8 }; s.ItemInnerSpacing = { 8, 6 }; s.CellPadding = { 8, 5 };
    s.ScrollbarSize = 10; s.GrabMinSize = 12; s.WindowBorderSize = s.ChildBorderSize = s.PopupBorderSize = 1; s.FrameBorderSize = 0; s.TabBarBorderSize = 1; s.TabBarOverlineSize = 0;
    s.SeparatorTextBorderSize = 1; s.SeparatorTextPadding = { 0, 8 }; s.DisabledAlpha = .45f;
    auto* c = s.Colors;
    const auto white = [](float a) { return ImVec4{ 1, 1, 1, a }; };
    c[ImGuiCol_Text] = kText; c[ImGuiCol_TextDisabled] = kDim; c[ImGuiCol_WindowBg] = kBack; c[ImGuiCol_ChildBg] = {}; c[ImGuiCol_PopupBg] = { .086f, .096f, .12f, .99f };
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = kLine; c[ImGuiCol_SeparatorHovered] = Fade(kGold, .5f); c[ImGuiCol_SeparatorActive] = kGold;
    c[ImGuiCol_FrameBg] = white(.065f); c[ImGuiCol_FrameBgHovered] = white(.10f); c[ImGuiCol_FrameBgActive] = white(.14f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = kSide;
    c[ImGuiCol_Button] = white(.08f); c[ImGuiCol_ButtonHovered] = white(.14f); c[ImGuiCol_ButtonActive] = Fade(kGold, .45f);
    c[ImGuiCol_Header] = Fade(kGold, .16f); c[ImGuiCol_HeaderHovered] = Fade(kGold, .24f); c[ImGuiCol_HeaderActive] = Fade(kGold, .32f);
    c[ImGuiCol_CheckboxSelectedBg] = Fade(kGold, .20f); c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = kGold; c[ImGuiCol_SliderGrabActive] = { 1, .84f, .52f, 1 };
    c[ImGuiCol_Tab] = {}; c[ImGuiCol_TabHovered] = Fade(kGold, .22f); c[ImGuiCol_TabSelected] = Fade(kGold, .20f); c[ImGuiCol_TabSelectedOverline] = kGold;
    c[ImGuiCol_TabDimmed] = {}; c[ImGuiCol_TabDimmedSelected] = Fade(kGold, .14f);
    c[ImGuiCol_ScrollbarBg] = {}; c[ImGuiCol_ScrollbarGrab] = white(.12f); c[ImGuiCol_ScrollbarGrabHovered] = white(.20f); c[ImGuiCol_ScrollbarGrabActive] = Fade(kGold, .6f);
    c[ImGuiCol_ResizeGrip] = {}; c[ImGuiCol_ResizeGripHovered] = Fade(kGold, .35f); c[ImGuiCol_ResizeGripActive] = Fade(kGold, .6f);
    c[ImGuiCol_TableHeaderBg] = white(.05f); c[ImGuiCol_TableBorderStrong] = c[ImGuiCol_TableBorderLight] = kLine; c[ImGuiCol_TableRowBgAlt] = white(.025f);
    c[ImGuiCol_PlotHistogram] = kGold; c[ImGuiCol_TextSelectedBg] = Fade(kGold, .35f); c[ImGuiCol_NavCursor] = kGold;
}
// The Farm Counter's windows are laid out for small letters, narrow gaps and nearly square corners.
struct Tight {
    explicit Tight(bool on) : m_on(on), m_was(ImGui::GetStyle()) {
        if (!on) return;
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowPadding = { 8, 8 }; s.FramePadding = { 6, 3 }; s.ItemSpacing = { 8, 4 }; s.ItemInnerSpacing = { 5, 4 }; s.CellPadding = { 5, 2 }; s.SeparatorTextPadding = { 0, 4 };
        s.WindowRounding = 5; s.ChildRounding = 4; s.FrameRounding = 3; s.PopupRounding = 4; s.IndentSpacing = 16;
        s.Colors[ImGuiCol_DragDropTarget] = kGold;   // what the plugin takes as the accent
        ImGui::PushFont(nullptr, 15.0f);
    }
    ~Tight() {
        if (!m_on) return;
        ImGui::PopFont();
        const float scale = ImGui::GetStyle().FontSizeBase; ImGui::GetStyle() = m_was; ImGui::GetStyle().FontSizeBase = scale;
    }
    Tight(const Tight&) = delete; Tight& operator=(const Tight&) = delete;
private:
    bool m_on; ImGuiStyle m_was;
};
inline void Big(const char* text, float size, ImVec4 color = kText) { ImGui::PushFont(bold, size); ImGui::TextColored(color, "%s", text); ImGui::PopFont(); }
// 0 to 1 and back over a moment
inline float Slide(ImGuiID id, bool to) {
    float* at = ImGui::GetStateStorage()->GetFloatRef(id, to ? 1.0f : 0.0f);
    *at = std::clamp(*at + (to ? 1 : -1) * ImGui::GetIO().DeltaTime * 8, 0.0f, 1.0f);
    return *at * *at * (3 - 2 * *at);
}
inline bool Switch(const char* id, bool* on) {
    const float h = 22, w = 40; const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(id, { w, h });
    if (hit) *on = !*on;
    const float t = Slide(ImGui::GetID(id), *on);
    const auto mix = [t](float a, float b) { return a + (b - a) * t; };
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, { p.x + w, p.y + h }, ImGui::GetColorU32({ mix(.22f, kGold.x), mix(.24f, kGold.y), mix(.29f, kGold.z), ImGui::IsItemHovered() ? 1 : .92f }), h / 2);
    d->AddCircleFilled({ p.x + mix(h / 2, w - h / 2), p.y + h / 2 }, h / 2 - 3, IM_COL32(255, 255, 255, 245), 24);
    return hit;
}
inline bool Nav(const char* icon, const char* name, bool here, bool off) {
    const ImVec2 p = ImGui::GetCursorScreenPos(); const float w = ImGui::GetContentRegionAvail().x, h = 40;
    const bool hit = ImGui::InvisibleButton(name, { w, h }), over = ImGui::IsItemHovered();
    const float t = Slide(ImGui::GetID(name), here);
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (over && !here) d->AddRectFilled(p, { p.x + w, p.y + h }, IM_COL32(255, 255, 255, 12), 8);
    if (t > 0) { d->AddRectFilled(p, { p.x + w, p.y + h }, ImGui::GetColorU32(Fade(kGold, .15f * t)), 8); d->AddRectFilled({ p.x, p.y + h / 2 - 9 * t }, { p.x + 3, p.y + h / 2 + 9 * t }, ImGui::GetColorU32(kGold), 2); }
    const float y = p.y + (h - ImGui::GetFontSize()) / 2;
    d->AddText({ p.x + 15, y }, ImGui::GetColorU32(here ? kGold : kDim), icon);
    d->AddText({ p.x + 45, y }, ImGui::GetColorU32(here || over ? kText : kDim), name);
    if (off) { const float n = ImGui::CalcTextSize("off").x; d->AddText({ p.x + w - n - 12, y }, ImGui::GetColorU32(Fade(kDim, .7f)), "off"); }
    return hit;
}
inline void Card(const char* id, const char* icon, const char* title, float width = 0) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard); ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 16, 14 });
    ImGui::BeginChild(id, { width, 0 }, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(); ImGui::PopStyleColor();
    ImGui::TextColored(kGold, "%s", icon); ImGui::SameLine(); Big(title, 17);
}
inline void EndCard() { ImGui::EndChild(); }
inline bool GoldButton(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Button, Fade(kGold, .18f)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Fade(kGold, .30f)); ImGui::PushStyleColor(ImGuiCol_Text, kGold);
    const bool hit = ImGui::Button(text); ImGui::PopStyleColor(3); return hit;
}
}
