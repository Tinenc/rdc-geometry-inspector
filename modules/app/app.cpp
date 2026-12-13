#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include "json.hpp"
#include "os.hpp"
#include "rdc_abi.h"
#include <string>
#include <charconv>
using namespace rdc;

// The EXE creates no window of its own. scene.dll owns the single D3D12/ImGui
// window (picker and viewer are two phases of the same frame loop).
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::string dir = os::exe_dir();
    HMODULE h = LoadLibraryW(os::path(os::join(dir, "scene.dll")).c_str());
    if (!h) {
        MessageBoxW(nullptr, L"缺少 scene.dll；请将 RdcInspector.exe 与六个模块 DLL 放在同一目录。",
                    L"RDC Geometry Inspector", MB_ICONERROR);
        return 1;
    }
    auto fn = (rdc_fn)GetProcAddress(h, "rdc_scene");
    if (!fn) { MessageBoxW(nullptr, L"scene.dll 缺少 rdc_scene 入口。", L"RDC Geometry Inspector", MB_ICONERROR); return 1; }
    Json q;
    bool headless = false, snapshot = false;
    std::string capture;
    int argc = 0; auto av = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        std::string a = os::utf8(av[i]);
        if (a == "--headless") headless = true;
        else if (a == "--snapshot") snapshot = true;
        else if(a.starts_with("--event-probe=")||a=="--whole-frame"){auto v=q.root.find("args")?*q.root.find("args"):Json::arr();jpush(v,Json::str(a));jset(q.root,"args",std::move(v));}
        else if (a == "--event-colour"||a == "--draw-colour") jset(q.root,a=="--draw-colour"?"drawColour":"eventColour",Json::boolean_(true));
        else if (a == "--draws") jset(q.root,"drawMode",Json::boolean_(true));
        else if (a.starts_with("--draw-event=")) {
            int n=0; auto end=a.data()+a.size(); auto [last,err]=std::from_chars(a.data()+13,end,n);
            if (err!=std::errc{} || last!=end || n<=0) { LocalFree(av); CoUninitialize(); return 2; }
            jset(q.root,"drawMode",Json::boolean_(true)); jset(q.root,"drawEvent",Json::num(n));
        }
        else if (a == "--auto-start") jset(q.root, "autoStart", Json::boolean_(true));
        else if (os::starts_with(a, "--game=")) jset(q.root, "game", Json::str(a.substr(7)));
        else if (os::starts_with(a, "--map=")) jset(q.root, "mapPath", Json::str(a.substr(6)));
        else if (os::starts_with(a, "--renderdoc=")) jset(q.root, "renderdoc", Json::str(a.substr(12)));
        else capture = a;
    }
    LocalFree(av);
    jset(q.root, "shaderDir", Json::str(dir));
    jset(q.root, "headless", Json::boolean_(headless));
    jset(q.root, "snapshot", Json::boolean_(snapshot));
    if (!capture.empty()) jset(q.root, "capture", Json::str(capture));
    auto r = Json::parse(fn(q.dump().c_str()));
    CoUninitialize();
    return r.root.boolean("ok", false) ? 0 : 1;
}
