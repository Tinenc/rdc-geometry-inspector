#include "module.hpp"
#include <algorithm>
#include <filesystem>
#include <set>
#include <vector>
using namespace rdc;

namespace {

struct ReplayCandidate {
    std::string workerExe;
    std::string dllPath;
    std::string backendName;
};

static std::string canonical_lower(const std::string &p) {
    std::error_code ec;
    auto c = std::filesystem::weakly_canonical(os::path(p), ec);
    std::string s = ec ? os::str(os::path(p).lexically_normal()) : os::str(c);
    return os::lower(s);
}

static bool is_default_standard_hint(const std::string &raw, const std::string &exeDir) {
    if (raw.empty()) return true;
    std::string low = canonical_lower(raw);
    for (const auto &d : {
             std::string("C:\\Program Files\\RenderDoc\\qrenderdoc.exe"),
             std::string("C:\\Program Files\\RenderDoc\\renderdoc.dll"),
             std::string("C:\\Program Files\\RenderDoc"),
             os::join(exeDir, "renderdoc.dll"),
             exeDir}) {
        if (low == canonical_lower(d)) return true;
    }
    return false;
}

static void add_candidate(std::vector<ReplayCandidate> &out, std::set<std::string> &seen,
                          const std::string &exeDir, const std::string &dllPath,
                          bool isTinecma, const std::string &name) {
    if (!os::is_file(dllPath)) return;
    std::string worker = os::join(exeDir, isTinecma ? "RdcTinecmaWorker.exe" : "RdcReplayWorker.exe");
    if (!os::is_file(worker)) return;
    std::string key = canonical_lower(dllPath) + "|" + (isTinecma ? "t" : "r");
    if (!seen.insert(key).second) return;
    out.push_back({worker, dllPath, name});
}

static void add_from_hint(std::vector<ReplayCandidate> &out, std::set<std::string> &seen,
                          const std::string &exeDir, const std::string &hint) {
    if (hint.empty()) return;
    std::string low = os::lower(hint);
    if (os::is_file(hint)) {
        std::string fname = os::lower(os::filename(hint));
        std::string dir = os::dirname(hint);
        if (fname == "tinecmatool.dll") add_candidate(out, seen, exeDir, hint, true, "TinecmaTool");
        else if (fname == "qtinecmatool.exe") add_candidate(out, seen, exeDir, os::join(dir, "TinecmaTool.dll"), true, "TinecmaTool");
        else if (fname == "renderdoc.dll") add_candidate(out, seen, exeDir, hint, false, "RenderDoc");
        else if (fname == "qrenderdoc.exe") add_candidate(out, seen, exeDir, os::join(dir, "renderdoc.dll"), false, "RenderDoc");
    } else if (os::is_dir(hint)) {
        add_candidate(out, seen, exeDir, os::join(hint, "TinecmaTool.dll"), true, "TinecmaTool");
        add_candidate(out, seen, exeDir, os::join(hint, "renderdoc.dll"), false, "RenderDoc");
    }
    (void)low;
}

static std::vector<ReplayCandidate> build_candidates(const Json &q, const std::string &exeDir) {
    std::vector<ReplayCandidate> out;
    std::set<std::string> seen;

    std::string userHint = q.root.string("renderdoc");
    std::string userDir = q.root.string("renderdocDir");
    bool explicitCustom = !is_default_standard_hint(userHint, exeDir) || !is_default_standard_hint(userDir, exeDir);

    if (explicitCustom) {
        add_from_hint(out, seen, exeDir, userHint);
        add_from_hint(out, seen, exeDir, userDir);
    }

    // Prefer TinecmaTool v1.46 when installed (supports COD IW9 / DF / modern D3D12 Placed+Barrier+Sparse as well as standard captures).
    add_candidate(out, seen, exeDir, os::join(exeDir, "TinecmaTool.dll"), true, "TinecmaTool (bundled)");
    add_candidate(out, seen, exeDir, "C:\\Program Files\\GraphicsDebugger-Steam-Cod\\x64\\Development\\TinecmaTool.dll", true, "TinecmaTool v1.46 (Steam-Cod)");
    add_candidate(out, seen, exeDir, "C:\\Program Files\\GraphicsDebugger-DF研究\\x64\\BreadDevelopment\\TinecmaTool.dll", true, "TinecmaTool v1.46 (Bread)");
    add_candidate(out, seen, exeDir, "C:\\Program Files\\GraphicsDebugger-DF研究\\x64\\Development\\TinecmaTool.dll", true, "TinecmaTool v1.46 (DF)");

    // Standard RenderDoc backends (bundled or system install).
    add_from_hint(out, seen, exeDir, userHint);
    add_from_hint(out, seen, exeDir, userDir);
    add_candidate(out, seen, exeDir, os::join(exeDir, "renderdoc.dll"), false, "RenderDoc (bundled)");
    add_candidate(out, seen, exeDir, "C:\\Program Files\\RenderDoc\\renderdoc.dll", false, "RenderDoc (system)");
    return out;
}

} // namespace

static Json::Value handle(const Json &q) {
    std::string outDir = q.root.string("out");
    if (outDir.empty()) throw std::runtime_error("missing out dir");
    os::make_dirs(outDir);

    std::string exeDir = os::exe_dir();
    auto candidates = build_candidates(q, exeDir);
    if (candidates.empty()) {
        throw std::runtime_error("未找到可用的回放 Worker 或 RenderDoc/TinecmaTool DLL。");
    }

    std::string reqFile = os::join(outDir, "replay-request.json");
    std::string resFile = os::join(outDir, "replay-response.json");
    os::write_text(reqFile, q.dump(2));

    bool hasFallback = false;
    Json fallbackRes;
    std::string combinedWarnings;
    std::string aggregatedLog;

    for (size_t idx = 0; idx < candidates.size(); ++idx) {
        const auto &cand = candidates[idx];
        os::remove_file(resFile);

        std::wstring args = os::quote_arg(L"--dll") + L" " + os::quote_arg(os::wide(cand.dllPath)) +
                            L" " + os::quote_arg(L"--req") + L" " + os::quote_arg(os::wide(reqFile)) +
                            L" " + os::quote_arg(L"--res") + L" " + os::quote_arg(os::wide(resFile));

        std::string workerOut = os::join(outDir, "worker-stdout.log");
        auto proc = os::run(os::wide(cand.workerExe), args, workerOut, {}, INFINITE);
        std::string thisLog;
        std::string logName = q.root.boolean("axesOnly") ? "axes-replay.log" : "replay.log";
        if (os::is_file(os::join(outDir, logName))) {
            thisLog = os::read_text(os::join(outDir, logName));
        }

        if (!os::is_file(resFile)) {
            std::string msg = "Replay worker exited (" + std::to_string(proc.code) + ") without response on " + cand.backendName;
            if (!combinedWarnings.empty()) combinedWarnings += " || ";
            combinedWarnings += msg;
            if (!thisLog.empty()) aggregatedLog += "--- " + cand.backendName + " ---\n" + thisLog + "\n";
            continue;
        }

        auto res = Json::parse(os::read_text(resFile));
        if (!res.root.boolean("ok", false)) {
            std::string err = res.root.string("error", "worker error");
            if (!combinedWarnings.empty()) combinedWarnings += " || ";
            combinedWarnings += "[" + cand.backendName + "] " + err;
            if (!thisLog.empty()) aggregatedLog += "--- " + cand.backendName + " ---\n" + thisLog + "\n";
            continue;
        }

        Json::Value meta = res.root.object("meta");
        jset(meta, "replayBackend", Json::str(cand.backendName));
        if (!meta.has("replayWarning")) {
            if (!aggregatedLog.empty() && !thisLog.empty()) {
                os::write_text(os::join(outDir, logName), aggregatedLog + "--- " + cand.backendName + " ---\n" + thisLog);
            }
            os::remove_file(reqFile);
            os::remove_file(resFile);
            os::remove_file(workerOut);
            jset(res.root, "meta", std::move(meta));
            return res.root;
        }

        // OpenCapture failed in this backend; preserve fallback (it still extracted thumbnail) and try next backend.
        if (!combinedWarnings.empty()) combinedWarnings += " || ";
        combinedWarnings += "[" + cand.backendName + "] " + meta.string("replayWarning");
        if (!thisLog.empty()) aggregatedLog += "--- " + cand.backendName + " ---\n" + thisLog + "\n";
        if (!hasFallback) {
            jset(res.root, "meta", std::move(meta));
            fallbackRes = res;
            hasFallback = true;
        }
    }

    os::remove_file(reqFile);
    os::remove_file(resFile);
    os::remove_file(os::join(outDir, "worker-stdout.log"));

    if (hasFallback) {
        std::string logName = q.root.boolean("axesOnly") ? "axes-replay.log" : "replay.log";
        if (!aggregatedLog.empty()) os::write_text(os::join(outDir, logName), aggregatedLog);
        Json::Value meta = fallbackRes.root.object("meta");
        jset(meta, "replayWarning", Json::str(combinedWarnings));
        jset(meta, "replayDiagnostics", Json::str("RenderDoc replay failed; only the embedded RGB thumbnail is available. " + combinedWarnings));
        os::write_text(os::join(outDir, "replay.json"), (Json{.root = meta}).dump(2));
        jset(fallbackRes.root, "meta", std::move(meta));
        return fallbackRes.root;
    }
    throw std::runtime_error(combinedWarnings.empty() ? "Replay worker failed" : combinedWarnings);
}

RDC_MODULE(rdc_replay, handle)
