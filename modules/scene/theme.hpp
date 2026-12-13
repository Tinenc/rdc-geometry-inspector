#pragma once
// Single visual language for both the picker and the inspector: EVA / NERV
// terminal palette — near-black violet, phosphor green, warning orange.
#include "imgui.h"
#include <filesystem>
#include <cstdlib>
#include <cstdio>

namespace theme {
inline constexpr ImVec4 bg        = {0.043f, 0.039f, 0.071f, 1.00f}; // #0B0A12
inline constexpr ImVec4 surface   = {0.090f, 0.082f, 0.157f, 1.00f}; // #171528
inline constexpr ImVec4 raised    = {0.137f, 0.125f, 0.220f, 1.00f}; // #232038
inline constexpr ImVec4 border    = {0.290f, 0.239f, 0.420f, 1.00f}; // #4A3D6B
inline constexpr ImVec4 text      = {0.949f, 0.937f, 0.902f, 1.00f}; // #F2EFE6
inline constexpr ImVec4 muted     = {0.569f, 0.541f, 0.639f, 1.00f}; // #918AA3
inline constexpr ImVec4 accent    = {0.714f, 1.000f, 0.235f, 1.00f}; // #B6FF3C phosphor green
inline constexpr ImVec4 accentDim = {0.290f, 0.478f, 0.129f, 1.00f}; // #4A7A21
inline constexpr ImVec4 violet    = {0.541f, 0.420f, 1.000f, 1.00f}; // #8A6BFF
inline constexpr ImVec4 danger   = {1.000f, 0.302f, 0.180f, 1.00f}; // #FF4D2E
inline constexpr ImVec4 good     = {0.714f, 1.000f, 0.235f, 1.00f};

inline ImFont* loadFonts(ImGuiIO& io) {
    std::filesystem::path win = _wgetenv(L"WINDIR") ? _wgetenv(L"WINDIR") : L"C:/Windows";
    auto ui = win / L"Fonts/segoeui.ttf";
    ImFont* latin = std::filesystem::exists(ui)
        ? io.Fonts->AddFontFromFileTTF(ui.string().c_str(), 15.0f) : nullptr;
    // Chinese glyphs merge into the same atlas/font so mixed Latin/CN strings
    // keep one baseline and one visual weight.
    auto cn = win / L"Fonts/msyh.ttc";
    if (std::filesystem::exists(cn)) {
        ImFontConfig cfg; cfg.MergeMode = true;
        io.Fonts->AddFontFromFileTTF(cn.string().c_str(), 15.0f, &cfg,
                                     io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    }
    return latin;
}

inline void apply() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowPadding       = {16.f, 16.f};
    s.FramePadding        = {9.f, 6.f};
    s.ItemSpacing         = {8.f, 9.f};
    s.ItemInnerSpacing    = {6.f, 6.f};
    s.IndentSpacing       = 14.f;
    s.ScrollbarSize       = 10.f;
    s.GrabMinSize         = 10.f;
    s.WindowBorderSize    = 0.f;
    s.ChildBorderSize     = 1.f;
    s.PopupBorderSize     = 1.f;
    s.FrameBorderSize     = 1.f;
    s.WindowRounding      = 0.f;   // hard edges on the big surfaces
    s.ChildRounding       = 3.f;
    s.FrameRounding       = 3.f;
    s.PopupRounding       = 3.f;
    s.ScrollbarRounding   = 4.f;
    s.GrabRounding        = 3.f;
    s.TabRounding         = 3.f;
    s.WindowTitleAlign    = {0.f, 0.5f};
    s.HoverFlagsForTooltipMouse = ImGuiHoveredFlags_Stationary | ImGuiHoveredFlags_DelayShort;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text]                  = text;
    c[ImGuiCol_TextDisabled]          = muted;
    c[ImGuiCol_WindowBg]              = bg;
    c[ImGuiCol_ChildBg]               = surface;
    c[ImGuiCol_PopupBg]               = surface;
    c[ImGuiCol_Border]                = border;
    c[ImGuiCol_BorderShadow]          = {0,0,0,0};
    c[ImGuiCol_FrameBg]               = raised;
    c[ImGuiCol_FrameBgHovered]        = {0.19f, 0.17f, 0.29f, 1.f};
    c[ImGuiCol_FrameBgActive]         = {0.24f, 0.21f, 0.36f, 1.f};
    c[ImGuiCol_TitleBg]               = bg;
    c[ImGuiCol_TitleBgActive]         = bg;
    c[ImGuiCol_TitleBgCollapsed]      = bg;
    c[ImGuiCol_MenuBarBg]             = surface;
    c[ImGuiCol_ScrollbarBg]           = bg;
    c[ImGuiCol_ScrollbarGrab]         = raised;
    c[ImGuiCol_ScrollbarGrabHovered]  = border;
    c[ImGuiCol_ScrollbarGrabActive]   = accentDim;
    c[ImGuiCol_CheckMark]             = accent;
    c[ImGuiCol_SliderGrab]            = accent;
    c[ImGuiCol_SliderGrabActive]      = accent;
    c[ImGuiCol_Button]                = raised;
    c[ImGuiCol_ButtonHovered]         = {0.24f, 0.21f, 0.36f, 1.f};
    c[ImGuiCol_ButtonActive]          = accentDim;
    c[ImGuiCol_Header]                = raised;
    c[ImGuiCol_HeaderHovered]         = {0.24f, 0.21f, 0.36f, 1.f};
    c[ImGuiCol_HeaderActive]          = accentDim;
    c[ImGuiCol_Separator]             = border;
    c[ImGuiCol_SeparatorHovered]      = violet;
    c[ImGuiCol_SeparatorActive]       = accent;
    c[ImGuiCol_ResizeGrip]            = border;
    c[ImGuiCol_ResizeGripHovered]     = accentDim;
    c[ImGuiCol_ResizeGripActive]      = accent;
    c[ImGuiCol_Tab]                   = raised;
    c[ImGuiCol_TabHovered]            = accentDim;
    c[ImGuiCol_TabActive]             = {0.29f, 0.48f, 0.13f, 1.f};
    c[ImGuiCol_TabUnfocused]          = raised;
    c[ImGuiCol_TabUnfocusedActive]    = raised;
    c[ImGuiCol_PlotLines]             = accent;
    c[ImGuiCol_PlotLinesHovered]      = accent;
    c[ImGuiCol_PlotHistogram]         = accent;
    c[ImGuiCol_PlotHistogramHovered]  = accent;
    c[ImGuiCol_TextSelectedBg]        = {0.29f, 0.48f, 0.13f, 0.65f};
    c[ImGuiCol_DragDropTarget]        = accent;
    c[ImGuiCol_NavHighlight]          = accent;
    c[ImGuiCol_NavWindowingHighlight] = accent;
    c[ImGuiCol_NavWindowingDimBg]     = {0.f, 0.f, 0.f, 0.55f};
    c[ImGuiCol_ModalWindowDimBg]      = {0.f, 0.f, 0.f, 0.60f};
}

// Slider value is drawn by ourselves: white text with a dark outline stays
// readable when the grab passes underneath while dragging. ImGui's own value
// text is suppressed by passing "" as the format.
inline void sliderValue(const char* text) {
    ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    ImVec2 center{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f};
    ImVec2 size = ImGui::CalcTextSize(text);
    ImVec2 origin{center.x - size.x * 0.5f, center.y - size.y * 0.5f};
    auto* dl = ImGui::GetWindowDrawList();
    const ImU32 outline = IM_COL32(0, 0, 0, 220);
    for (float dx : {-1.f, 0.f, 1.f})
        for (float dy : {-1.f, 0.f, 1.f})
            if (dx || dy) dl->AddText({origin.x + dx, origin.y + dy}, outline, text);
    dl->AddText(origin, IM_COL32(255, 255, 255, 255), text);
}

inline void sliderValuef(const char* fmt, double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), fmt, v);
    sliderValue(buf);
}

// Section heading: small caps-style label above a hairline rule.
inline void section(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    ImGui::SeparatorText(label);
    ImGui::PopStyleColor();
}
} // namespace theme
