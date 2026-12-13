#pragma once
// Import orchestration for the unified ImGui window. Lives in scene.dll so the
// picker and the viewer share one HWND and one message loop.
#include "json.hpp"
#include "os.hpp"
#include "rdc_abi.h"
#include <atomic>
#include <mutex>
#include <map>
#include <string>
#include <thread>

namespace pipeline {
using namespace rdc;
struct Modules {
    std::string dir;
    std::map<std::string, rdc_fn> fn;
    bool load(const std::string &d) {
        dir = d;
        static const std::pair<const char *, const char *> entries[] = {
            {"common", "rdc_common"}, {"replay", "rdc_replay"}, {"importer", "rdc_import"},
            {"assets", "rdc_assets"}, {"link", "rdc_link"}};
        for (auto &[dll, sym] : entries) {
            HMODULE h = LoadLibraryW(os::path(os::join(dir, std::string(dll) + ".dll")).c_str());
            auto f = h ? (rdc_fn)GetProcAddress(h, sym) : nullptr;
            if (!f) return false;
            fn[dll] = f;
        }
        return true;
    }
    Json call(const std::string &name, const Json::Value &v) const {
        auto it = fn.find(name);
        if (it == fn.end()) throw std::runtime_error("module not loaded: " + name);
        Json j; j.root = v;
        auto r = Json::parse(it->second(j.dump().c_str()));
        if (!r.root.boolean("ok", false)) throw std::runtime_error(r.root.string("error", name + " failed"));
        return r;
    }
    static Json::Value make(std::initializer_list<std::pair<std::string, Json::Value>> kv) {
        Json::Value v = Json::obj();
        for (auto &[k, x] : kv) jset(v, k, x);
        return v;
    }
};

struct Config {
    std::string capture, game, mapPath, renderdoc, exeDir;
    bool wire = true, force = false, drawMode = false;
    int drawEvent = 0;
    std::string prefsPath() {
        auto la = os::env("LOCALAPPDATA");
        return os::join(os::join(la, "RdcGeometryViewer"), "picker.json");
    }
    void load() {
        try {
            auto j = Json::parse(os::read_text(prefsPath()));
            game = j.root.string("game"); renderdoc = j.root.string("qrenderdoc");
            wire = j.root.boolean("wire", true);
            capture = j.root.string("recent");
        } catch (...) {}
        if (renderdoc.empty()) {
            for (const auto &q : {
                     std::string("C:\\Program Files\\GraphicsDebugger-Steam-Cod\\x64\\Development\\qTinecmaTool.exe"),
                     std::string("C:\\Program Files\\GraphicsDebugger-DF研究\\x64\\BreadDevelopment\\qTinecmaTool.exe"),
                     std::string("C:\\Program Files\\RenderDoc\\qrenderdoc.exe")}) {
                if (os::is_file(q)) { renderdoc = q; break; }
            }
        }
    }
    void save() {
        Json j; jset(j.root, "game", Json::str(game)); jset(j.root, "recent", Json::str(capture));
        jset(j.root, "qrenderdoc", Json::str(renderdoc)); jset(j.root, "wire", Json::boolean_(wire));
        os::make_dirs(os::dirname(prefsPath()));
        os::write_text(prefsPath(), j.dump(2));
    }
    std::string findRenderdoc() const {
        if (!renderdoc.empty() && os::is_file(renderdoc)) return renderdoc;
        wchar_t p[32768];
        for (const auto &c : {
                 os::join(exeDir, "TinecmaTool.dll"),
                 os::join(exeDir, "renderdoc.dll"),
                 std::string("C:\\Program Files\\GraphicsDebugger-Steam-Cod\\x64\\Development\\TinecmaTool.dll"),
                 std::string("C:\\Program Files\\GraphicsDebugger-DF研究\\x64\\BreadDevelopment\\TinecmaTool.dll"),
                 std::string("C:\\Program Files\\RenderDoc\\renderdoc.dll")}) {
            if (os::is_file(c)) return c;
        }
        if (SearchPathW(nullptr, L"qrenderdoc.exe", nullptr, 32768, p, nullptr)) return os::utf8(p);
        throw std::runtime_error("请选择安装目录中的 qrenderdoc.exe 或 qTinecmaTool.exe。");
    }
};

struct State {
    Config cfg;
    Modules mod;
    std::atomic<bool> busy{false}, done{false};
    std::string status, error, dataset, session, capture, shaderDir;
    std::thread worker;
    std::vector<std::string> logs;
    mutable std::mutex mtx;
    void log(const std::string &s) { std::lock_guard<std::mutex> lk(mtx); logs.push_back(s); status = s; }
    std::string snapshotStatus() const { std::lock_guard<std::mutex> lk(mtx); return status; }
    std::string snapshotError() const { std::lock_guard<std::mutex> lk(mtx); return error; }
    std::vector<std::string> snapshotLogs() const { std::lock_guard<std::mutex> lk(mtx); return logs; }
    void start() {
        if (busy) return;
        if (!os::is_file(cfg.capture)) { error = "请先选择一份 RDC 文件。"; return; }
        if (!cfg.mapPath.empty() && !os::is_file(cfg.mapPath)) { error = "指定的 JSON 文件不存在。"; return; }
        cfg.save(); { std::lock_guard<std::mutex> lk(mtx); busy = true; done = false; error.clear(); logs.clear(); status = "正在准备…"; }
        worker = std::thread([this] { run(); }); worker.detach();
    }
    void run() {
        try {
            auto prep = mod.call("importer", Modules::make({{"op", Json::str("prepare")}, {"capture", Json::str(cfg.capture)},
                {"renderdoc", Json::str(cfg.findRenderdoc())}, {"wire", Json::boolean_(cfg.wire)}, {"force", Json::boolean_(cfg.force)}, {"drawMode",Json::boolean_(cfg.drawMode)}, {"drawEvent",Json::num(cfg.drawEvent)}}));
            std::string dataset = prep.root.string("dataset");
            Json manifest;
            if (prep.root.boolean("cached")) {
                log("使用此 RDC 的缓存。");
                manifest = Json{.root = prep.root.object("manifest")};
            } else {
                std::string out = prep.root.string("out");
                os::make_dirs(out);
                log("RenderDoc 正在离线回放；大帧首次导入可能需要几分钟。");
                std::string rdPath = cfg.findRenderdoc();
                mod.call("replay", Modules::make({{"capture", Json::str(cfg.capture)}, {"out", Json::str(out)},
                    {"renderdoc", Json::str(rdPath)},
                    {"renderdocDir", Json::str(os::dirname(rdPath))},
                    {"axesOnly", Json::boolean_(false)}, {"drawMode",Json::boolean_(cfg.drawMode)}, {"drawEvent",Json::num(cfg.drawEvent)}, {"wire", Json::boolean_(cfg.wire)}}));
                for (auto n : {"capture.png", "back.png"}) {
                    auto png = os::join(out, n);
                    if (os::is_file(png)) mod.call("common", Modules::make({{"op", Json::str("png10")},
                        {"path", Json::str(png)}, {"out", Json::str(png + ".rgb10")}}));
                }
                log("正在构建 RGB 与逐像素网格索引…");
                auto fin = mod.call("importer", Modules::make({{"op", Json::str("finish")}, {"dir", Json::str(out)},
                    {"digest", Json::str(prep.root.string("digest"))}, {"capture", Json::str(cfg.capture)}}));
                bool anyKeys = false;
                for (auto &f : os::list_dir(out, ".keys")) if (os::starts_with(os::filename(f), "hw_")) { anyKeys = true; break; }
                if (anyKeys) {
                    try {
                        auto stat = mod.call("link", Modules::make({{"op", Json::str("link")}, {"dir", Json::str(out)}})).root;
                        stat.obj.erase(std::remove_if(stat.obj.begin(), stat.obj.end(), [](auto &kv) { return kv.first == "ok"; }), stat.obj.end());
                        jset(fin.root, "hwOwnerLink", std::move(stat));
                        auto vp = mod.call("importer", Modules::make({{"op", Json::str("visibilityPatches")}, {"dir", Json::str(out)},
                            {"out", Json::str(out)}, {"width", Json::num(fin.root.number("width"))}, {"height", Json::num(fin.root.number("height"))}}));
                        auto patch = Json::obj();
                        jset(patch, "triangles", Json::num(vp.root.number("triangles")));
                        jset(patch, "vertices", Json::num(vp.root.number("vertices")));
                        jset(patch, "adjacency", Json::num(vp.root.number("adjacency")));
                        jset(fin.root, "visibilityPatch", std::move(patch));
                    } catch (const std::exception &le) {
                        log("Mesh owner matching failed: " + std::string(le.what()));
                        jset(fin.root, "warnings", [&] { auto a = Json::arr(); for (auto &w : fin.root.array("warnings")) jpush(a, w); jpush(a, Json::str("Mesh owner matching failed; 3D point samples only.")); return a; }());
                        for (auto &f : os::list_dir(out, ".own")) os::remove_file(f);
                    }
                }
                os::write_text(os::join(out, "manifest.json"), fin.dump(2));
                mod.call("importer", Modules::make({{"op", Json::str("activate")}, {"dir", Json::str(out)}}));
                dataset = out; manifest = fin;
            }
            log("正在核对游戏包目录与本帧映射…");
            auto ids = Json::arr(); for (auto &x : manifest.root.array("meshIds")) jpush(ids, Json::num(x.num));
            auto res = mod.call("assets", Modules::make({
                {"op", Json::str("resolve")}, {"location", Json::str(cfg.game)}, {"capture", Json::str(cfg.capture)},
                {"digest", Json::str(manifest.root.string("captureSha256"))}, {"mapPath", Json::str(cfg.mapPath)},
                {"ids", std::move(ids)}, {"markers", Json::Value(manifest.root.object("markerMap"))}}));
            auto ctx = mod.call("importer", Modules::make({
                {"op", Json::str("context")}, {"dir", Json::str(dataset)}, {"capture", Json::str(cfg.capture)},
                {"game", Json::str(cfg.game)}, {"map", Json::str(cfg.mapPath)},
                {"matches", Json::Value(res.root.object("matches"))}, {"stats", Json::Value(res.root.object("stats"))},
                {"warnings", [&]{ Json::Value a=Json::arr(); for(auto &x:res.root.array("warnings")) jpush(a,x); return a; }()}}));
            this->dataset = dataset; session = ctx.root.string("session"); capture = cfg.capture;
            shaderDir = cfg.exeDir;
            log("准备完成");
            done = true;
        } catch (const std::exception &e) { std::lock_guard<std::mutex> lk(mtx); error = e.what(); }
        busy = false;
    }
};
} // namespace pipeline
