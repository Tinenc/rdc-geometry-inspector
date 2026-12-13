#pragma once
// Dear ImGui picker shown inside the one and only application window.
#include "imgui.h"
#include "theme.hpp"
#include "pipeline.hpp"
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>

namespace picker {
using namespace rdc;
inline std::string &field(pipeline::State &s, int i) {
    switch (i) { case 0: return s.cfg.capture; case 1: return s.cfg.game;
                 case 2: return s.cfg.mapPath; default: return s.cfg.renderdoc; }
}
inline std::string pickFile(const wchar_t *filter, const wchar_t *defExt) {
    wchar_t buf[32768] = {};
    OPENFILENAMEW of{sizeof(of)}; of.lpstrFilter = filter; of.lpstrFile = buf;
    of.nMaxFile = 32768; of.lpstrDefExt = defExt; of.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER;
    return GetOpenFileNameW(&of) ? os::utf8(buf) : std::string();
}
inline std::string pickDir() {
    wchar_t buf[32768] = {};
    BROWSEINFOW bi{}; bi.pszDisplayName = buf; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    auto pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return {};
    wchar_t path[32768]; SHGetPathFromIDListW(pidl, path); CoTaskMemFree(pidl);
    return os::utf8(path);
}

inline void draw(pipeline::State &s) {
    ImGuiIO &io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    constexpr float cardW = 620.f;
    const float x = std::max(24.f, (W - cardW) * 0.5f);
    const float y = std::max(40.f, H * 0.10f);

    ImGui::SetNextWindowPos({x, y});
    ImGui::SetNextWindowSize({cardW, 0});  // height follows content
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::surface);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24.f, 24.f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8.f, 11.f});
    ImGui::Begin("RdcInspector", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_AlwaysAutoResize);

    ImGui::TextColored(theme::violet, "RDC");
    ImGui::SameLine(0, 8.f);
    ImGui::TextUnformatted("GEOMETRY INSPECTOR");
    ImGui::TextDisabled("打开 RenderDoc 捕获");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    static const char *labels[] = {"CAPTURE", "PACKAGE", "ASSET MAP", "RENDERDOC"};
    static const bool optional[] = {false, true, true, true};
    constexpr float btnW = 84.f;
    const float inputW = ImGui::GetContentRegionAvail().x - btnW - 8.f;
    ImGui::BeginDisabled(s.busy);
    for (int i = 0; i < 4; ++i) {
        ImGui::TextColored(theme::muted, "%s", labels[i]);
        if (optional[i]) { ImGui::SameLine(0, 6.f); ImGui::TextDisabled("(OPTIONAL)"); }
        ImGui::SetNextItemWidth(inputW);
        char buf[32768]; strncpy_s(buf, field(s, i).c_str(), sizeof(buf) - 1);
        std::string id = "##field" + std::to_string(i);
        if (ImGui::InputText(id.c_str(), buf, sizeof(buf))) field(s, i) = buf;
        ImGui::SameLine(0, 8.f);
        if (ImGui::Button(("Browse##btn" + std::to_string(i)).c_str(), {btnW, 0})) {
            std::string r;
            switch (i) {
                case 0: r = pickFile(L"RenderDoc\0*.rdc\0\0", L"rdc"); break;
                case 1: r = pickDir(); if (r.empty()) r = pickFile(L"Unreal packages\0*.utoc;*.ucas;*.pak\0\0", L"utoc"); break;
                case 2: r = pickFile(L"Per-capture asset map\0*.json\0\0", L"json"); break;
                default: r = pickFile(L"RenderDoc / TinecmaTool\0qrenderdoc.exe;qTinecmaTool.exe;renderdoc.dll;TinecmaTool.dll\0\0", L"exe"); break;
            }
            if (!r.empty()) field(s, i) = r;
        }
    }
    ImGui::Spacing();
    ImGui::TextColored(theme::muted, "游戏包用于核对包名；要把某个运行时 ID 对到 UE 对象，还需同一捕获的 ID 映射。");
    ImGui::Spacing();
    ImGui::Checkbox("导出三维网格和精细线框 (推荐，首次较慢)", &s.cfg.wire);
    ImGui::Checkbox("仅查看普通 Draw（不推断实例或资产）", &s.cfg.drawMode);
    if(s.cfg.drawMode){ImGui::SetNextItemWidth(130);ImGui::InputInt("Draw EID (0 = auto)", &s.cfg.drawEvent);
        s.cfg.drawEvent=std::max(0,s.cfg.drawEvent);}
    ImGui::Checkbox("忽略缓存，重新导入", &s.cfg.force);
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Button, theme::accentDim);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::accent);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::bg);
    if (ImGui::Button("OPEN VIEWER", {ImGui::GetContentRegionAvail().x, 36.f})) s.start();
    ImGui::PopStyleColor(3);
    ImGui::EndDisabled();

    ImGui::Spacing();
    if (s.busy) ImGui::ProgressBar(-1.0f * (float)ImGui::GetTime(), {-1, 0}, "导入中…");
    std::string err = s.snapshotError(), st = s.snapshotStatus();
    if (!err.empty()) ImGui::TextColored(theme::danger, "%s", err.c_str());
    else if (!st.empty()) ImGui::TextDisabled("%s", st.c_str());
    else ImGui::TextDisabled("选择一份 RDC。未选游戏包也可以查看捕获。");

    auto logs = s.snapshotLogs();
    if (!logs.empty()) {
        ImGui::Spacing();
        theme::section("LOG");
        ImGui::BeginChild("log", {-1, std::min(160.f, (float)logs.size() * 19.f + 12.f)});
        for (auto &l : logs) ImGui::TextDisabled("%s", l.c_str());
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}
} // namespace picker
