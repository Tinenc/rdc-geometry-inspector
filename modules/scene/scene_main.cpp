#include "module.hpp"
#include "pipeline.hpp"
#include "picker.hpp"
#include <vector>
using namespace rdc;

extern int scene_main(int argc, char **argv);
extern "C" __declspec(dllimport) int __cdecl scene_load_dataset(const char *dataset, const char *session,
                              const char *capture, const char *shader_dir, int argc, char **argv);

static pipeline::State g_state;
static bool g_autoStart = false, g_autoFired = false, g_switched = false;
static std::string g_colourOption;

// Called by the ImGui frame loop in main.cpp while the picker is showing.
extern "C" __declspec(dllexport) bool __cdecl scene_picker_active() {
    if (!g_state.done) return true;
    // Import finished: load the dataset on the render thread before the frame
    // loop switches from picker::draw() to scene::ui().
    if (!g_state.busy && !g_switched) {
        g_switched = true;
        std::vector<std::string> args{"scene"};
        if(!g_colourOption.empty()) args.push_back(g_colourOption);
        std::vector<char *> av; for (auto &a : args) av.push_back(a.data()); av.push_back(nullptr);
        int rc = scene_load_dataset(g_state.dataset.c_str(), g_state.session.c_str(),
                                    g_state.capture.c_str(), g_state.shaderDir.c_str(),
                                    (int)args.size(), av.data());
        if (rc != 0) { g_state.error = "查看器初始化失败 (code " + std::to_string(rc) + ")"; g_state.done = false; g_switched = false; return true; }
        os::write_text(os::join(g_state.session, "renderer-ready"), "ok");
    }
    return false;
}
// Called from the viewer's "Open RDC..." button. Re-imports the chosen capture
// in this process: the frame loop returns to the picker while the worker runs,
// then the viewer state is reset and reloaded on the render thread.
extern "C" __declspec(dllexport) bool __cdecl scene_open_rdc() {
    if (g_state.busy) return false;
    std::string r = picker::pickFile(L"RenderDoc\0*.rdc\0\0", L"rdc");
    if (r.empty()) return false;
    g_state.cfg.capture = r;
    g_state.cfg.save();
    g_state.done = false;
    g_switched = false;
    g_autoFired = false;
    g_autoStart = true;
    return true;
}
extern "C" __declspec(dllexport) void __cdecl scene_picker_draw() {
    if (g_autoStart && !g_state.cfg.capture.empty() && !g_state.busy && !g_state.done && !g_autoFired) {
        g_autoFired = true; g_state.start();
    }
    picker::draw(g_state);
}

static Json::Value handle(const Json &q) {
    g_state.cfg.exeDir = q.root.string("shaderDir").empty() ? os::exe_dir() : q.root.string("shaderDir");
    g_state.cfg.load();
    g_colourOption=q.root.boolean("eventColour")?"--event-colour":q.root.boolean("drawColour")?"--draw-colour":"";
    g_state.cfg.drawMode=q.root.boolean("drawMode"); g_state.cfg.drawEvent=int(q.root.number("drawEvent",0));
    for (auto k : {"capture", "game", "mapPath", "renderdoc"}) {
        std::string v = q.root.string(k);
        if (!v.empty()) {
            if (std::string(k) == "capture") g_state.cfg.capture = v;
            else if (std::string(k) == "game") g_state.cfg.game = v;
            else if (std::string(k) == "mapPath") g_state.cfg.mapPath = v;
            else g_state.cfg.renderdoc = v;
        }
    }
    if (!g_state.mod.load(g_state.cfg.exeDir)) throw std::runtime_error("模块 DLL 加载失败");
    g_autoStart = q.root.boolean("autoStart");
    bool headless = q.root.boolean("headless");
    bool snapshot = q.root.boolean("snapshot");
    std::vector<std::string> args{"scene"};
    for (auto &a : q.root.array("args")) args.push_back(a.str);
    if (!g_colourOption.empty()) args.push_back(g_colourOption);
    if (snapshot) { args.push_back("--snapshot"); if(g_colourOption.empty()){args.push_back("--whole-frame");} }
    auto setEnv = [](const wchar_t *key, const std::wstring &val) {
        SetEnvironmentVariableW(key, val.c_str());
        _wputenv_s(key, val.c_str());
    };
    if (headless || snapshot) {
        // Scripted mode: import synchronously, then load the dataset.
        g_state.start();
        while (g_state.busy) Sleep(50);
        if (!g_state.error.empty()) throw std::runtime_error(g_state.error);
        setEnv(L"RDC_DATASET", os::wide(g_state.dataset));
        setEnv(L"RDC_SESSION", os::wide(g_state.session));
        setEnv(L"RDC_CAPTURE", os::wide(g_state.capture));
        setEnv(L"RDC_SHADER_DIR", os::wide(g_state.shaderDir));
        g_state.done = true; g_switched = true;  // skip the picker panel
    } else {
        setEnv(L"RDC_SHADER_DIR", os::wide(g_state.cfg.exeDir));
    }
    std::vector<char *> av; for (auto &a : args) av.push_back(a.data()); av.push_back(nullptr);
    int rc = scene_main((int)args.size(), av.data());
    Json::Value v = Json::obj();
    jset(v, "ok", Json::boolean_(rc == 0));
    jset(v, "code", Json::num(rc));
    return v;
}
RDC_MODULE(rdc_scene, handle)
