#include "module.hpp"
#include <algorithm>
#include <cctype>
#include <map>
#include <regex>
#include <set>
#include <unordered_map>
using namespace rdc;
static constexpr uint32_t NIL = 0xffffffffu;
static uint32_t u32(const std::vector<uint8_t> &b, size_t o) {
    uint32_t v; if (o + 4 > b.size()) throw std::runtime_error("truncated TOC"); memcpy(&v, b.data() + o, 4); return v;
}
static std::string lower(std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); }); return s; }
static std::vector<std::string> split(const std::string &p) {
    std::vector<std::string> parts; std::string cur;
    for (char c : p) { if (c == '/' || c == '\\') { if (!cur.empty()) parts.push_back(cur), cur.clear(); } else cur += c; }
    if (!cur.empty()) parts.push_back(cur);
    return parts;
}
static std::string canonical_file(const std::string &p) {
    auto parts = split(p); parts.erase(std::remove_if(parts.begin(), parts.end(), [](auto &s) { return s == "." || s == ".."; }), parts.end());
    if (parts.empty()) return {};
    std::string last = lower(parts.back());
    if (!(os::ends_with(last, ".uasset") || os::ends_with(last, ".umap"))) return {};
    auto lowerParts = parts; for (auto &s : lowerParts) s = lower(s);
    auto it = std::find(lowerParts.begin(), lowerParts.end(), "content");
    if (it == lowerParts.end()) return {};
    size_t ci = it - lowerParts.begin();
    for (size_t i = 0; i < ci; ++i) if (lowerParts[i] == "plugins") return {};
    std::string mount = ci && lowerParts[ci - 1] == "engine" ? "Engine" : "Game";
    std::string tail;
    for (size_t i = ci + 1; i < parts.size(); ++i) tail += (tail.empty() ? "" : "/") + parts[i];
    auto dot = tail.rfind('.'); if (dot != std::string::npos) tail.resize(dot);
    if (tail.empty()) return {};
    return "/" + mount + "/" + tail;
}
// Read only loose package names and public IoStore directory indices (no asset payloads).
static std::vector<std::string> directory_index(const std::string &path) {
    auto h = os::read_file(path);
    if (h.size() < 100 || std::string(h.begin(), h.begin() + 16) != "-==--==--==--==-" || h[16] < 5 || h[16] > 8)
        throw std::runtime_error("unsupported TOC version");
    uint32_t H = u32(h, 20), n = u32(h, 24), blocks = u32(h, 28), bs = u32(h, 32), methods = u32(h, 36), ml = u32(h, 40), ds = u32(h, 52);
    uint8_t flags = h[80];
    if (flags & 2) throw std::runtime_error("encrypted index skipped");
    if (!(flags & 8) || !ds) return {};
    if (ds > 256 * 1024 * 1024) throw std::runtime_error("index exceeds size limit");
    uint64_t start = uint64_t(H) + uint64_t(n) * 22 + uint64_t(blocks) * bs + uint64_t(methods) * ml + 4ull * (u32(h, 84) + u32(h, 96));
    if (flags & 4) { uint32_t sig = u32(h, start); start += 4 + 2ull * sig + uint64_t(blocks) * 20; }
    std::vector<uint8_t> b(h.begin() + start, h.end());
    if (b.size() < ds) throw std::runtime_error("truncated index");
    b.resize(ds);
    size_t i = 0;
    auto integer = [&] { uint32_t x = u32(b, i); i += 4; return x; };
    auto string = [&]() -> std::string {
        int32_t nn; if (i + 4 > b.size()) throw std::runtime_error("invalid FString"); memcpy(&nn, b.data() + i, 4); i += 4;
        size_t nb = nn >= 0 ? nn : size_t(-nn) * 2;
        if (nb > 65536 || i + nb > b.size()) throw std::runtime_error("invalid FString");
        std::string v(b.begin() + i, b.begin() + i + nb); i += nb;
        if (nn < 0) {
            std::wstring w(nb / 2, L'\0'); memcpy(w.data(), v.data(), nb);
            v = os::utf8(w);
        }
        while (!v.empty() && v.back() == '\0') v.pop_back();
        return v;
    };
    auto table = [&](size_t s) { uint32_t nn = integer(); size_t st = i; i += size_t(nn) * s; if (i > b.size()) throw std::runtime_error("invalid TOC table"); return std::make_pair(st, nn); };
    std::string mount = string();
    auto [dsOff, nd] = table(16);
    auto [fsOff, nf] = table(12);
    uint32_t ns = integer();
    if (ns > (b.size() - i) / 4) throw std::runtime_error("invalid name count");
    std::vector<std::string> names; for (uint32_t k = 0; k < ns; ++k) names.push_back(string());
    if (!nd) return {};
    std::vector<std::pair<uint32_t, std::string>> pending{{0, mount}};
    std::set<uint32_t> seen, files;
    std::vector<std::string> out;
    while (!pending.empty()) {
        auto [ix, parent] = pending.back(); pending.pop_back();
        if (ix >= nd || seen.count(ix)) throw std::runtime_error("invalid directory link");
        seen.insert(ix);
        size_t o = dsOff + 16ull * ix;
        uint32_t nm = u32(b, o), k = u32(b, o + 4), s = u32(b, o + 8), fi = u32(b, o + 12);
        std::string parts = nm == NIL ? parent : parent + "/" + names[nm];
        while (parts.find("//") != std::string::npos) parts.replace(parts.find("//"), 2, "/");
        if (s != NIL) pending.push_back({s, parent});
        if (k != NIL) pending.push_back({k, parts});
        while (fi != NIL) {
            if (fi >= nf || files.count(fi)) throw std::runtime_error("invalid file link");
            files.insert(fi);
            size_t fo = fsOff + 12ull * fi;
            uint32_t fnm = u32(b, fo), next = u32(b, fo + 8);
            out.push_back(parts + "/" + names[fnm]);
            fi = next;
        }
    }
    return out;
}
struct Catalog {
    std::map<std::string, std::string> index;   // casefolded -> object path
    std::map<std::string, double> stats;
    std::vector<std::string> warnings;
};
static Catalog catalog(const std::string &location) {
    Catalog c;
    if (location.empty()) return c;
    if (!os::exists(location)) throw std::runtime_error("Game path does not exist: " + location);
    std::vector<std::string> tocs;
    auto add = [&](const std::string &p) { auto s = canonical_file(p); if (!s.empty()) c.index[lower(s)] = s; };
    if (os::is_file(location)) {
        std::string e = lower(os::suffix(location));
        if (e != ".pak" && e != ".utoc" && e != ".ucas") throw std::runtime_error("Select a game directory, .utoc, .ucas or .pak");
        auto p = os::replace_suffix(location, ".utoc");
        if (os::is_file(p)) tocs.push_back(p);
        else c.warnings.push_back("No readable companion .utoc; standalone .pak is not indexed.");
    } else {
        std::vector<std::string> stack{location};
        while (!stack.empty()) {
            auto d = stack.back(); stack.pop_back();
            std::error_code ec;
            for (auto &e : rdc::os::fs::directory_iterator(os::path(d), ec)) {
                auto p = os::str(e.path());
                if (e.is_directory()) stack.push_back(p);
                else {
                    std::string ext = lower(os::suffix(p));
                    if (ext == ".utoc") tocs.push_back(p);
                    else if (ext == ".uasset" || ext == ".umap") { c.stats["loose"]++; add(p); }
                    else if (ext == ".pak") c.stats["pak"]++;
                }
            }
        }
    }
    std::sort(tocs.begin(), tocs.end());
    for (auto &t : tocs) {
        c.stats["utoc"]++;
        try { for (auto &p : directory_index(t)) add(p); c.stats["readableTOCs"]++; }
        catch (const std::exception &e) { c.warnings.push_back(os::filename(t) + ": " + e.what()); }
    }
    c.stats["indexedPackages"] = (double)c.index.size();
    return c;
}
static Json::Value toJson(const Catalog &c) {
    auto v = Json::obj();
    auto idx = Json::obj(); for (auto &[k, s] : c.index) jset(idx, k, Json::str(s));
    jset(v, "index", std::move(idx));
    auto st = Json::obj(); for (auto &[k, n] : c.stats) jset(st, k, Json::num(n));
    jset(v, "stats", std::move(st));
    auto w = Json::arr(); for (auto &s : c.warnings) jpush(w, Json::str(s));
    jset(v, "warnings", std::move(w));
    return v;
}
static Json::Value handle(const Json &q) {
    std::string op = q.root.string("op");
    Json::Value v = Json::obj();
    if (op == "canonicalFile") {
        jset(v, "value", Json::str(canonical_file(q.root.string("path"))));
    } else if (op == "catalog") {
        v = toJson(catalog(q.root.string("location")));
    } else if (op == "resolve") {
        auto c = catalog(q.root.string("location"));
        std::string capture = q.root.string("capture"), digest = q.root.string("digest"), mapPath = q.root.string("mapPath");
        if (mapPath.empty()) mapPath = os::replace_suffix(capture, ".assets.json");
        std::set<uint32_t> ids; for (auto &x : q.root.array("ids")) ids.insert((uint32_t)x.num);
        std::map<std::string, std::set<std::string>> hints;
        for (auto &kv : q.root.object("markers").obj) {
            for (auto &x : kv.second.arr) hints[kv.first].insert(x.str);
        }
        if (os::is_file(mapPath)) {
            auto doc = Json::parse(os::read_text(mapPath));
            std::string sha = doc.root.string("capture_sha256");
            std::transform(sha.begin(), sha.end(), sha.begin(), [](unsigned char c) { return (char)tolower(c); });
            if (sha != digest) c.warnings.push_back("Map ignored: capture SHA-256 mismatch.");
            else for (auto &kv : doc.root.object("resources").obj)
                if (kv.second.kind == Json::Value::Kind::String) hints[kv.first].insert(kv.second.str);
        } else if (hints.empty()) c.warnings.push_back("No per-capture resource-to-object map or explicit marker. Runtime IDs are not package names.");
        auto matches = Json::obj();
        static const std::regex objPath(R"(/(Game|Engine)/[^\x00-\x1f.:\\]+(?:\.[^/\x00-\x1f.:\\]+)?)");
        for (auto &[key, values] : hints) {
            if (!std::all_of(key.begin(), key.end(), [](unsigned char c) { return isdigit(c); })) continue;
            if (key != std::to_string(std::stoull(key))) continue;
            uint64_t k = std::stoull(key);
            if (!ids.count((uint32_t)k) || k > 0xffffffffull) continue;
            if (values.size() != 1) { c.warnings.push_back("Conflicting paths for mesh " + key + "; not mapped."); continue; }
            std::string obj = *values.begin();
            if (!std::regex_match(obj, objPath)) continue;
            std::string pkg = obj.substr(0, obj.find('.'));
            if (c.index.count(lower(pkg))) jset(matches, key, Json::str(obj));
        }
        jset(v, "matches", std::move(matches));
        double mapped = 0; for (auto &kv : matches.obj) ++mapped;
        c.stats["mapped"] = mapped; c.stats["visibleMeshes"] = (double)ids.size();
        c.stats["mapped"] = (double)matches.obj.size(); c.stats["visibleMeshes"] = (double)ids.size();
        v = toJson(c); jset(v, "matches", std::move(matches));
    } else {
        throw std::runtime_error("unknown assets op: " + op);
    }
    if (!v.find("ok")) jset(v, "ok", Json::boolean_(true));
    return v;
}
RDC_MODULE(rdc_assets, handle)
