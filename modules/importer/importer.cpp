#include "module.hpp"
#include "capture_decode.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <numeric>
#include <set>
#include <unordered_map>
#include <unordered_set>
using namespace rdc;

static void put32(std::vector<uint8_t> &b, uint32_t v) { b.insert(b.end(), (uint8_t *)&v, (uint8_t *)&v + 4); }
static void putf(std::vector<uint8_t> &b, float v) { b.insert(b.end(), (uint8_t *)&v, (uint8_t *)&v + 4); }
template<class T> static T at(const std::vector<uint32_t> &a, size_t i) { T v; memcpy(&v, (uint8_t *)a.data() + i * sizeof(T), sizeof(T)); return v; }

struct Rgb10 { uint32_t w = 0, h = 0; std::vector<uint32_t> px; };
static Rgb10 png10(const std::string &file) {
    auto b = os::read_file(file);
    // common.dll owns the WIC decoder; this module reads its packed output.
    // `file` here is already a .rgb10 binary produced by common.png10.
    if (b.size() < 8) throw std::runtime_error("short rgb10");
    uint32_t w, h; memcpy(&w, b.data(), 4); memcpy(&h, b.data() + 4, 4);
    Rgb10 r; r.w = w; r.h = h;
    r.px.resize((b.size() - 8) / 4);
    memcpy(r.px.data(), b.data() + 8, r.px.size() * 4);
    return r;
}

// Cache generation for the point-cloud reconstruction topology. Older caches
// lack the 3D-neighbour adjacency test and must be rebuilt on load.
static constexpr uint32_t patchAdjacency = 1;
struct PatchStat { uint32_t triangles = 0, vertices = 0; };
static PatchStat visibility_patches(const std::string &d, const Decoded &dec, const std::string &outDir) {
    uint32_t w = dec.w, h = dec.h;
    auto cam = os::read_file(os::join(d, "camera.bin"));
    if (cam.size() != 24) throw std::runtime_error("uncalibrated camera");
    float proj[6]; memcpy(proj, cam.data(), 24);
    if (!(std::isfinite(proj[0]) && std::isfinite(proj[1]) && std::isfinite(proj[5]) && proj[0] > 0 && proj[1] > 0 && proj[5] > 0))
        throw std::runtime_error("uncalibrated camera");
    std::vector<uint32_t> linked;
    for (auto &kf : os::list_dir(d, ".keys")) {
        if (!os::starts_with(os::filename(kf), "hw_")) continue;
        auto ownf = os::replace_suffix(kf, ".own"), vkf = os::replace_suffix(kf, ".vkey");
        if (!os::is_file(ownf) || !os::is_file(vkf)) continue;
        auto own = u32File(ownf), vk = u32File(vkf);
        if (own.size() == vk.size()) for (size_t i = 0; i < own.size(); ++i) if (own[i] != 0xffffffffu) linked.push_back(vk[i]);
    }
    std::sort(linked.begin(), linked.end());
    linked.erase(std::unique(linked.begin(), linked.end()), linked.end());
    size_t N = size_t(w) * h;
    std::vector<float> wv(N, 0);
    std::vector<uint8_t> valid(N, 0);
    // Most pixels belong to clusters with no linked key at all. A dense
    // cluster bitmap rejects them without touching the hash set.
    size_t clusters = 0;
    for (uint32_t k : linked) clusters = std::max(clusters, size_t(k >> 7) + 1);
    std::vector<uint8_t> maybeLinked(clusters, 0);
    for (uint32_t k : linked) maybeLinked[k >> 7] = 1;
    auto isLinked = [&](uint32_t key) {
        size_t c = key >> 7;
        return c < maybeLinked.size() && maybeLinked[c] &&
               std::binary_search(linked.begin(), linked.end(), key);
    };
    for (size_t i = 0; i < N; ++i) {
        double z = dec.px[i].z;
        float q = proj[5] / (float)(z - proj[4]);
        if (std::isfinite(q) && q > 0) wv[i] = q;
        uint32_t key = dec.px[i].key;
        valid[i] = (key >> 7) != 0 && wv[i] > 0 && !isLinked(key);
    }
    // Per-instance triangle streams: selection3d.hpp draws one consecutive
    // owner range, so each group owns its vertices. A pixel corner shared by
    // two groups is emitted twice; that lets disconnected surfaces separate.
    struct Group { uint32_t owner; std::vector<uint8_t> geom; };
    std::vector<Group> groups;
    std::unordered_map<uint32_t, size_t> groupIndex;
    std::vector<std::array<float, 3>> pos(N);
    for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
        size_t i = size_t(y) * w + x;
        float depth = wv[i];
        // float32 arithmetic throughout; mixing in float64 changes one ULP.
        float px = (float)(2.0 * (x + .5) / w - 1.0) * depth;
        float py = (float)(1.0 - 2.0 * (y + .5) / h) * depth;
        pos[i] = {(px - proj[2] * depth) / proj[0], (py - proj[3] * depth) / proj[1], depth};
    }
    // A sample is "near" another when its 3D distance is on the scale of the
    // local pixel footprint, not when the four depth values happen to match:
    // distant samples with the same depth can be arbitrarily far apart in 3D.
    auto nearby = [&](size_t i, size_t j, float scale) {
        auto &a = pos[i], &b = pos[j];
        double dx = double(a[0]) - b[0], dy = double(a[1]) - b[1], dz = double(a[2]) - b[2];
        double r = 2.0 * scale;
        return dx * dx + dy * dy + dz * dz <= r * r;
    };
    uint32_t tris = 0;
    std::vector<uint8_t> covered(N, 0);
    auto emit = [&](Group &g, const std::array<float, 3> &v) {
        size_t at = g.geom.size(); g.geom.resize(at + 12); memcpy(g.geom.data() + at, v.data(), 12);
    };
    for (uint32_t y = 0; y + 1 < h; ++y) for (uint32_t x = 0; x + 1 < w; ++x) {
        size_t tl = size_t(y) * w + x, tr = tl + 1, bl = tl + w, br = bl + 1;
        if (!valid[tl] || !valid[tr] || !valid[bl] || !valid[br]) continue;
        uint32_t inst = dec.px[tl].inst;
        if (dec.px[tr].inst != inst || dec.px[bl].inst != inst || dec.px[br].inst != inst) continue;
        float mx = std::max({wv[tl], wv[tr], wv[bl], wv[br]}), mn = std::min({wv[tl], wv[tr], wv[bl], wv[br]});
        if (!(mx < 1.05 * mn)) continue;
        // Local pixel footprint, derived from the captured camera projection.
        float sx = mx / proj[0] * (2.f / w), sy = mx / proj[1] * (2.f / h);
        float scale = std::hypot(sx, sy);
        bool ht = nearby(tl, tr, scale) && nearby(bl, br, scale);
        bool vt = nearby(tl, bl, scale) && nearby(tr, br, scale);
        if (!ht && !vt) continue;
        // Split along the shorter 3D diagonal so both triangles stay local.
        // Choosing by pixel geometry instead can pick a diagonal that spans a
        // depth/width discontinuity when the depth values happen to match.
        auto dist2 = [&](size_t i, size_t j) {
            auto &a = pos[i], &b = pos[j];
            double dx = double(a[0]) - b[0], dy = double(a[1]) - b[1], dz = double(a[2]) - b[2];
            return dx * dx + dy * dy + dz * dz;
        };
        bool splitBC = dist2(tr, bl) <= dist2(tl, br);
        // Only connect a diagonal when its endpoints are actually neighbours;
        // otherwise emit the two triangles that the surviving grid edges allow.
        bool d1 = splitBC && nearby(tr, bl, scale), d2 = !splitBC && nearby(tl, br, scale);
        auto gi = groupIndex.find(inst);
        if (gi == groupIndex.end()) {
            gi = groupIndex.emplace(inst, groups.size()).first;
            groups.push_back({inst, {}});
        }
        Group &g = groups[gi->second];
        auto &a = pos[tl], &b = pos[tr], &c = pos[bl], &e = pos[br];
        auto put = [&](const std::array<float, 3> &a1, const std::array<float, 3> &a2, const std::array<float, 3> &a3) {
            emit(g, a1); emit(g, a2); emit(g, a3);
        };
        if (ht && vt && d1) { put(a, c, b); put(b, c, e); tris += 2; }
        else if (ht && vt && d2) { put(a, c, e); put(a, e, b); tris += 2; }
        else if (ht && d1) { put(b, c, e); ++tris; }
        else if (vt && d2) { put(a, c, e); ++tris; }
        else if (ht && d2) { put(a, b, e); ++tris; }
        else if (vt && d1) { put(a, b, c); ++tris; }
        else continue;
        covered[tl] = covered[tr] = covered[bl] = covered[br] = true;
    }
    std::vector<uint8_t> geometry, owners;
    for (auto &g : groups) {
        geometry.insert(geometry.end(), g.geom.begin(), g.geom.end());
        size_t at = owners.size(), n = g.geom.size() / 12;
        owners.resize(at + 4 * n);
        auto *dst = (uint32_t *)(owners.data() + at);
        for (size_t i = 0; i < n; ++i) dst[i] = g.owner;
    }
    uint32_t n = (uint32_t)(geometry.size() / 12), cov = 0;
    for (bool c : covered) cov += c;
    std::vector<uint8_t> bin; put32(bin, w); put32(bin, h); put32(bin, n); put32(bin, cov);
    bin.insert(bin.end(), geometry.begin(), geometry.end());
    os::write_file(os::join(outDir, "vis_patches.bin"), bin.data(), bin.size());
    os::write_file(os::join(outDir, "vis_patches.own"), owners.data(), owners.size());
    std::vector<uint8_t> mask((N + 7) / 8, 0);
    for (size_t i = 0; i < N; ++i) if (covered[i]) mask[i / 8] |= 1 << (i % 8);
    os::write_file(os::join(outDir, "vis_patches.mask"), mask.data(), mask.size());
    return {tris, n};
}
struct Manifest {
    Json doc;
    std::string profile() const { return doc.root.string("profile", "rgb-only"); }
    uint32_t w() const { return (uint32_t)doc.root.number("width"); }
    uint32_t h() const { return (uint32_t)doc.root.number("height"); }
    uint32_t frame() const { return (uint32_t)doc.root.number("frame"); }
};
static Manifest load_manifest(const std::string &d) {
    Manifest m; m.doc = Json::parse(os::read_text(os::join(d, "manifest.json"))); return m;
}
static void save_manifest(const std::string &d, const Json &j) { os::write_text(os::join(d, "manifest.json"), j.dump(2)); }
static bool patches_ready(const std::string &d, uint32_t w, uint32_t h, const PatchStat &st) {
    try {
        auto m = load_manifest(d);
        if ((uint32_t)m.doc.root.object("visibilityPatch").number("adjacency") != patchAdjacency) return false;
        auto b = os::read_file(os::join(d, "vis_patches.bin"));
        if (b.size() < 16) return false;
        uint32_t bw, bh, n, cov; memcpy(&bw, b.data(), 4); memcpy(&bh, b.data() + 4, 4); memcpy(&n, b.data() + 8, 4); memcpy(&cov, b.data() + 12, 4);
        return bw == w && bh == h && cov <= w * h && n == 3 * st.triangles && (n || !cov) &&
               b.size() == 16 + 12ull * n &&
               os::file_size(os::join(d, "vis_patches.own")) == 4ull * n &&
               os::file_size(os::join(d, "vis_patches.mask")) == (uint64_t(w) * h + 7) / 8;
    } catch (...) { return false; }
}

static std::string cache_base() {
    auto p = os::path(os::exe_dir()).lexically_normal();
    auto w = p.native();
    if (!w.starts_with(L"\\\\?\\")) w = w.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + w.substr(2) : L"\\\\?\\" + w;
    return os::join(os::utf8(w), "cache");
}

static Json finish(const std::string &d, const std::string &digest, const std::string &capture) {
    auto meta = Json::parse(os::read_text(os::join(d, "replay.json")));
    uint32_t frame = (uint32_t)meta.root.number("frame");
    auto warn = Json::arr();
    for (auto k : {"backbufferWarning", "geometryWarning"}) if (meta.root.has(k)) jpush(warn, Json::str(meta.root.string(k)));
    if (meta.root.has("replayDiagnostics")) jpush(warn, Json::str(meta.root.string("replayDiagnostics")));
    if (meta.root.has("replayWarning")) {
        std::string s = meta.root.string("replayWarning");
        auto p = s.find_last_of('\n'); jpush(warn, Json::str("Replay incomplete: " + s.substr(p == std::string::npos ? 0 : p + 1)));
    }
    // RGB layers: prefer captured thumbnail, then replayed backbuffer.
    std::string srcPng10, backPng10, backRaw;
    uint32_t pw = 0, ph = 0, bw = 0, bh = 0;
    if (os::is_file(os::join(d, "capture.png"))) {
        // common.png10 converts WIC-decoded PNG into a packed .rgb10 sidecar.
        auto sidecar = os::join(d, "capture.png.rgb10");
        if (!os::is_file(sidecar)) throw std::runtime_error("PNG decode requires common module");
        srcPng10 = sidecar;
        auto r = png10(sidecar); pw = r.w; ph = r.h;
    }
    if (meta.root.has("back")) {
        auto &a = meta.root.array("back"); if (a.size() == 2) { bw = (uint32_t)a[0].num; bh = (uint32_t)a[1].num; }
        if (os::is_file(os::join(d, "back.rgb10"))) backRaw = os::join(d, "back.rgb10");
        else if (os::is_file(os::join(d, "back.png.rgb10"))) backRaw = os::join(d, "back.png.rgb10");
    }
    if (srcPng10.empty() && backRaw.empty()) throw std::runtime_error("Capture has neither a usable thumbnail nor a readable present image; see replay.log.");
    uint32_t w = srcPng10.empty() ? bw : pw, h = srcPng10.empty() ? bh : ph;
    {
        std::vector<uint8_t> pack;
        put32(pack, 0x31424752); put32(pack, frame); put32(pack, w); put32(pack, h);
        put32(pack, srcPng10.empty() ? 0 : (backRaw.empty() ? 0 : bw));
        put32(pack, srcPng10.empty() ? 0 : (backRaw.empty() ? 0 : bh));
        auto primary = srcPng10.empty() ? backRaw : srcPng10;
        auto a = os::read_file(primary);
        auto off = (os::ends_with(primary, ".png.rgb10")) ? 8 : 0;   // WIC sidecar carries w,h header
        if (a.size() < off) throw std::runtime_error("short rgb10");
        pack.insert(pack.end(), a.begin() + off, a.end());
        if (!srcPng10.empty() && !backRaw.empty()) { auto b = os::read_file(backRaw); auto bo = os::ends_with(backRaw, ".png.rgb10") ? 8 : 0; pack.insert(pack.end(), b.begin() + bo, b.end()); }
        os::write_file(os::join(d, "image.rgbpack"), pack.data(), pack.size());
    }
    Decoded dec;
    bool hasgeo = false;
    const std::string metaProfile = meta.root.string("profile");
    if (metaProfile == "d3d12-depth-v1" && meta.root.has("geometry")) {
        auto &g = meta.root.array("geometry");
        if (g.size() == 2) {
            uint32_t gw = (uint32_t)g[0].num, gh = (uint32_t)g[1].num;
            try {
                if (!gw || !gh || uint64_t(gw) * gh > 20'000'000)
                    throw std::runtime_error("depth dimensions out of range");
                auto depthRaw = os::read_file(os::join(d, "d3d12_depth.bin"));
                auto hitsRaw = os::read_file(os::join(d, "main_hits.bin"));
                const size_t npx = size_t(gw) * gh;
                if (depthRaw.size() != npx * 4 || hitsRaw.size() != npx * 12)
                    throw std::runtime_error("mismatched d3d12 depth/hit dimensions");
                dec.w = gw; dec.h = gh;
                dec.rows = {{1, 0, 1, 0}};
                dec.resources = 1;
                dec.px.resize(npx);
                bool anyResidual = false;
                for (size_t i = 0; i < npx; ++i) {
                    uint32_t tri = 0;
                    float z = 0.f;
                    memcpy(&tri, hitsRaw.data() + i * 12 + 4, 4);
                    memcpy(&z, depthRaw.data() + i * 4, 4);
                    if (!std::isfinite(z)) z = 0.f;
                    if (tri == 0 && z > 1e-6f) {
                        dec.px[i] = {(1u << 7) | 1u, 1u, z};
                        anyResidual = true;
                    } else {
                        dec.px[i] = {0u, 0xffffffffu, z};
                    }
                }
                dec.visibleKeys = anyResidual ? 1u : 0u;
                hasgeo = true; w = gw; h = gh;
            } catch (const std::exception &e) {
                jpush(warn, Json::str(std::string("D3D12 depth scene rejected: ") + e.what()));
            }
        }
    } else if (meta.root.has("geometry")) {
        auto &g = meta.root.array("geometry");
        if (g.size() == 2) {
            uint32_t gw = (uint32_t)g[0].num, gh = (uint32_t)g[1].num;
            try { dec = decode(d, gw, gh, requiredLayout(metaProfile)); hasgeo = !dec.rows.empty(); w = gw; h = gh; }
            catch (const std::exception &e) { jpush(warn, Json::str(std::string("Geometry rejected: ") + e.what())); }
        }
    }
    uint32_t generic = 0;
    for (auto &f : os::list_dir(d, ".bin")) if (os::starts_with(os::filename(f), "gmesh_")) ++generic;
    if (!hasgeo) {
        if (warn.arr.empty()) jpush(warn, Json::str(generic ? "Ordinary draw geometry; Nanite ownership is unverified." : "No recognised Nanite visibility pass or supported draw geometry."));
        dec = {}; dec.w = w; dec.h = h; dec.px.assign(size_t(w) * h, {0, 0xffffffffu, 0});
        for (auto &f : os::list_dir(d, ".bin")) if (os::starts_with(os::filename(f), "hw_")) os::remove_file(f);
    }
    {
        size_t head = 28 + 16 * dec.rows.size();
        std::vector<uint8_t> gmap(head + 12 * dec.px.size());
        auto *hdr = (uint32_t *)gmap.data();
        hdr[0] = 0x32504d47; hdr[1] = frame; hdr[2] = w; hdr[3] = h;
        hdr[4] = (uint32_t)dec.rows.size(); hdr[5] = dec.resources; hdr[6] = dec.visibleKeys;
        memcpy(gmap.data() + 28, dec.rows.data(), 16 * dec.rows.size());
        memcpy(gmap.data() + head, dec.px.data(), 12 * dec.px.size());
        os::write_file(os::join(d, "geometry.gmap"), gmap.data(), gmap.size());
    }
    for (auto n : {"t0.bin", "t2.bin", "t9.bin", "t10.bin", "t12.bin", "b2.bin", "d3d12_depth.bin", "back.rgb10", "back.png", "capture.png.rgb10", "back.png.rgb10"}) os::remove_file(os::join(d, n));
    if (hasgeo) {
        bool anyKeys = false;
        for (auto &f : os::list_dir(d, ".keys")) if (os::starts_with(os::filename(f), "hw_")) { anyKeys = true; break; }
        if (anyKeys) {
            // LinkTriangles is now link.dll; the app passes its result in via request.
            // finish() leaves owner files untouched; prepare() calls link.dll.
        }
        if (os::is_file(os::join(d, "camera.bin"))) {
            try {
                auto st = visibility_patches(d, dec, d);
                jset(meta.root, "visibilityPatch", [&] { auto o = Json::obj(); jset(o, "triangles", Json::num(st.triangles)); jset(o, "vertices", Json::num(st.vertices)); jset(o, "adjacency", Json::num(patchAdjacency)); return o; }());
            } catch (const std::exception &ex) {
                jpush(warn, Json::str(std::string("Visibility patches skipped: ") + ex.what()));
                for (auto n : {"vis_patches.bin", "vis_patches.own", "vis_patches.mask"}) os::remove_file(os::join(d, n));
            }
        }
    }
    jset(meta.root, "capture", Json::str(os::filename(capture)));
    jset(meta.root, "captureSha256", Json::str(digest));
    jset(meta.root, "cacheVersion", Json::str(RDC_CACHE_VERSION));
    jset(meta.root, "profile", Json::str(hasgeo ? meta.root.string("profile") : (generic ? "generic-draw-v1" : "rgb-only")));
    jset(meta.root, "width", Json::num(w)); jset(meta.root, "height", Json::num(h));
    jset(meta.root, "instances", Json::num((double)dec.rows.size()));
    auto ids = Json::arr();
    { std::set<uint32_t> s; for (auto &r : dec.rows) s.insert(r[2]); for (auto x : s) jpush(ids, Json::num(x)); }
    jset(meta.root, "meshIds", std::move(ids));
    jset(meta.root, "visibleTriangleKeys", Json::num(dec.visibleKeys));
    uint32_t batches = 0; for (auto &f : os::list_dir(d, ".bin")) if (os::starts_with(os::filename(f), "hw_")) ++batches;
    jset(meta.root, "hwBatches", Json::num(batches));
    jset(meta.root, "genericMeshes", Json::num(generic));
    jset(meta.root, "warnings", std::move(warn));
    jset(meta.root, "hasSecond", Json::boolean_(!srcPng10.empty() && !backRaw.empty()));
    jset(meta.root, "primary", Json::str(srcPng10.empty() ? "Replayed backbuffer" : "Captured image"));
    return meta;
}

static Json::Value handle(const Json &q) {
    std::string op = q.root.string("op"), d = q.root.string("dir");
    Json::Value v = Json::obj();
    if (op == "decode") {
        auto a = q.root.array("dims");
        auto dec = decode(d, (uint32_t)a.at(0).num, (uint32_t)a.at(1).num, requiredLayout(q.root.string("profile","gow-nanite-v1")));
        jset(v, "rows", Json::num((double)dec.rows.size())); jset(v, "resources", Json::num(dec.resources)); jset(v, "visibleKeys", Json::num(dec.visibleKeys));
        auto rows = Json::arr(); for (auto &r : dec.rows) { auto a2 = Json::arr(); for (uint32_t x : r) jpush(a2, Json::num(x)); jpush(rows, std::move(a2)); }
        jset(v, "rowValues", std::move(rows));
    } else if (op == "visibilityPatches") {
        uint32_t w = (uint32_t)q.root.number("width"), h = (uint32_t)q.root.number("height");
        Decoded dec;
        if (os::is_file(os::join(d, "t12.bin"))) dec = decode(d, w, h, requiredLayout(Json::parse(os::read_text(os::join(d,"replay.json"))).root.string("profile")));
        else {
            // After finish() the transient replay buffers are gone; the
            // published geometry.gmap carries the same per-pixel samples.
            auto b = os::read_file(os::join(d, "geometry.gmap"));
            uint32_t tag, rows; memcpy(&tag, b.data(), 4); memcpy(&rows, b.data() + 16, 4);
            if (tag != 0x32504d47 || b.size() != 28 + 16ull * rows + 12ull * w * h) throw std::runtime_error("invalid geometry.gmap");
            dec.w = w; dec.h = h; dec.px.resize(size_t(w) * h);
            auto px = (uint8_t *)b.data() + 28 + 16ull * rows;
            for (size_t i = 0; i < dec.px.size(); ++i) {
                uint32_t key, inst, z; memcpy(&key, px + i * 12, 4); memcpy(&inst, px + i * 12 + 4, 4); memcpy(&z, px + i * 12 + 8, 4);
                dec.px[i] = {key, inst, 0}; memcpy(&dec.px[i].z, &z, 4);
            }
        }
        auto st = visibility_patches(d, dec, q.root.string("out", d));
        jset(v, "triangles", Json::num(st.triangles)); jset(v, "vertices", Json::num(st.vertices)); jset(v, "adjacency", Json::num(patchAdjacency));
    } else if (op == "patchesReady") {
        auto m = load_manifest(d);
        auto &p = m.doc.root.object("visibilityPatch");
        jset(v, "value", Json::boolean_(patches_ready(d, m.w(), m.h(), {(uint32_t)p.number("triangles"), (uint32_t)p.number("vertices")})));
    } else if (op == "finish") {
        v = finish(d, q.root.string("digest"), q.root.string("capture")).root;
    } else if (op == "prepare") {
        std::string capture = q.root.string("capture"), renderdoc = q.root.string("renderdoc");
        bool wire = q.root.boolean("wire", true), force = q.root.boolean("force");
        if (!os::is_file(capture) || os::lower(os::suffix(capture)) != ".rdc") throw std::runtime_error("请选择存在的 .rdc 文件。");
        std::string digest = os::sha256_file(capture);
        int draw = int(q.root.number("drawEvent",0));
        std::string variant = q.root.boolean("drawMode") ? "draw-" + std::to_string(draw) : (wire ? "wire" : "visibility");
        std::string base = os::join(os::join(cache_base(), digest), variant);
        if (!os::make_dirs(base)) throw std::runtime_error("无法创建程序旁的缓存目录，请将程序放在可写文件夹：" + base);
        jset(v, "cacheVersion", Json::str(RDC_CACHE_VERSION));
        std::string pointer = os::join(base, "active");
        if (!force && os::is_file(pointer)) {
            std::string name = os::read_text(pointer);
            if (!name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char c) { return isalnum(c); })) {
                std::string cur = os::join(base, name);
                if (os::is_file(os::join(cur, "manifest.json")) && os::is_file(os::join(cur, "image.rgbpack")) && os::is_file(os::join(cur, "geometry.gmap"))) {
                    auto m = load_manifest(cur);
                    if (m.doc.root.string("captureSha256") == digest && m.doc.root.string("cacheVersion") == RDC_CACHE_VERSION) {
                        jset(v, "ok", Json::boolean_(true));
                        jset(v, "cached", Json::boolean_(true)); jset(v, "dataset", Json::str(cur));
                        jset(v, "manifest", m.doc.root);
                        return v;
                    }
                }
            }
        }
        // Replay + finish are orchestrated by the EXE (modules stay independent).
        jset(v, "cached", Json::boolean_(false)); jset(v, "digest", Json::str(digest));
        jset(v, "out", Json::str(os::join(base, os::uuid())));
        jset(v, "renderdoc", Json::str(renderdoc));
        jset(v, "wire", Json::boolean_(wire));
    } else if (op == "activate") {
        // Publish a completed generation as the active cache entry.
        std::string base = os::dirname(d), tmp = os::join(base, os::filename(d) + ".tmp");
        os::write_text(tmp, os::filename(d));
        if (!os::rename_replace(tmp, os::join(base, "active"))) throw std::runtime_error("cannot publish cache pointer");
    } else if (op == "enrichPatches") {
        auto m = load_manifest(d);
        if ((layoutFor(m.profile()) != nullptr || m.profile() == "d3d12-depth-v1") && os::is_file(os::join(d, "camera.bin"))) {
            auto &p = m.doc.root.object("visibilityPatch");
            PatchStat st{(uint32_t)p.number("triangles"), (uint32_t)p.number("vertices")};
            if (!patches_ready(d, m.w(), m.h(), st)) {
                // Rebuild from the already-published geometry.gmap on a staging dir.
                std::string stage = os::join(d, "patch-stage-" + os::uuid());
                os::make_dirs(stage);
                auto b = os::read_file(os::join(d, "geometry.gmap"));
                if (b.size() < 28) throw std::runtime_error("可见性缓存不完整，请勾选「忽略缓存，重新导入」。");
                uint32_t tag, fr, w, h, rows; memcpy(&tag, b.data(), 4); memcpy(&fr, b.data() + 4, 4); memcpy(&w, b.data() + 8, 4); memcpy(&h, b.data() + 12, 4); memcpy(&rows, b.data() + 16, 4);
                if (tag != 0x32504d47 || fr != m.frame() || w != m.w() || h != m.h() || !w || uint64_t(w) * h > 20'000'000 || b.size() != 28 + 16ull * rows + 12ull * w * h)
                    throw std::runtime_error("可见性缓存不完整，请勾选「忽略缓存，重新导入」。");
                Decoded dec; dec.w = w; dec.h = h; dec.px.resize(size_t(w) * h);
                auto px = (uint8_t *)b.data() + 28 + 16ull * rows;
                for (size_t i = 0; i < dec.px.size(); ++i) {
                    uint32_t key, inst, z; memcpy(&key, px + i * 12, 4); memcpy(&inst, px + i * 12 + 4, 4); memcpy(&z, px + i * 12 + 8, 4);
                    dec.px[i] = {key, inst, 0}; memcpy(&dec.px[i].z, &z, 4);
                }
                auto st2 = visibility_patches(d, dec, stage);
                auto updated = m.doc;
                jset(updated.root, "visibilityPatch", [&] { auto o = Json::obj(); jset(o, "triangles", Json::num(st2.triangles)); jset(o, "vertices", Json::num(st2.vertices)); jset(o, "adjacency", Json::num(patchAdjacency)); return o; }());
                os::write_text(os::join(stage, "manifest.json"), updated.dump(2));
                if (!patches_ready(stage, w, h, st2)) throw std::runtime_error("重建网格数据校验失败。");
                for (auto n : {"vis_patches.own", "vis_patches.mask", "vis_patches.bin", "manifest.json"})
                    if (!os::rename_replace(os::join(stage, n), os::join(d, n))) throw std::runtime_error("stage publish failed");
                jset(v, "rebuilt", Json::boolean_(true));
            }
        }
    } else if (op == "context") {
        auto m = load_manifest(d);
        std::string session = os::join(os::join(d, "sessions"), os::uuid());
        os::make_dirs(session);
        // names.tsv: runtime mesh id -> UE object path (sorted).
        std::map<uint32_t, std::string> matches;
        for (auto &kv : q.root.object("matches").obj)
            if (kv.second.kind == Json::Value::Kind::String) matches[(uint32_t)std::stoul(kv.first)] = kv.second.str;
        std::string names;
        for (auto &[id, obj] : matches) names += std::to_string(id) + "\t" + obj + "\n";
        os::write_text(os::join(session, "names.tsv"), names);
        // visible-meshes.tsv
        std::string report = "runtime_mesh_id\tue_object_path\tstatus\n";
        for (auto &x : m.doc.root.array("meshIds")) {
            uint32_t id = (uint32_t)x.num;
            report += std::to_string(id) + "\t" + (matches.count(id) ? matches[id] : "") + "\t" +
                      (matches.count(id) ? "capture map + package index" : "unresolved") + "\n";
        }
        os::write_text(os::join(session, "visible-meshes.tsv"), report);
        auto sj = Json::obj();
        jset(sj, "game", Json::str(q.root.string("game")));
        jset(sj, "capture", Json::str(q.root.string("capture")));
        jset(sj, "map", Json::str(q.root.string("map")));
        Json::Value st = Json::obj(); for (auto &kv : q.root.object("stats").obj) jset(st, kv.first, kv.second); jset(sj, "stats", std::move(st));
        Json::Value wa = Json::arr(); for (auto &x : q.root.array("warnings")) jpush(wa, x); jset(sj, "warnings", std::move(wa));
        os::write_text(os::join(session, "session.json"), (Json{.root = sj}).dump(2));
        std::string panel = m.doc.root.string("primary") + "\n";
        double indexed = q.root.object("stats").number("indexedPackages"), mapped = q.root.object("stats").number("mapped"), vis = q.root.object("stats").number("visibleMeshes");
        if (!q.root.string("game").empty())
            panel += "Package catalog: " + std::to_string((int)indexed) + " | Mapped: " + std::to_string((int)mapped) + "/" + std::to_string((int)vis) + "\n";
        else panel += "No game package selected.\n";
        panel += os::filename(q.root.string("capture")) + "\n";
        if (m.doc.root.object("layoutEvidence").has("clusterSlot")) {
            auto &e=m.doc.root.object("layoutEvidence");
            panel+="Nanite layout: "+m.profile()+" | t"+std::to_string(int(e.number("clusterSlot")))+
                " | "+std::to_string(int(e.number("clusterRecordBytes")))+" bytes/cluster | depth EID "+
                std::to_string(int(m.doc.root.number("depthEvent")))+"\n";
        } else if (m.profile() == "d3d12-depth-v1") {
            auto &e=m.doc.root.object("layoutEvidence");
            panel+="D3D12 main depth: "+std::to_string(m.w())+"x"+std::to_string(m.h())+" | "+
                std::to_string(int(e.number("drawsExported")))+" 3D draws | depth EID "+
                std::to_string(int(m.doc.root.number("depthEvent")))+"\n";
        }
        for (auto &w : m.doc.root.array("warnings")) panel += w.str + "\n";
        for (auto &w : q.root.array("warnings")) panel += w.str + "\n";
        os::write_text(os::join(session, "panel.txt"), panel);
        jset(v, "session", Json::str(session));
        jset(v, "manifest", m.doc.root);
    } else {
        throw std::runtime_error("unknown import op: " + op);
    }
    if (!v.find("ok")) jset(v, "ok", Json::boolean_(true));
    return v;
}
RDC_MODULE(rdc_import, handle)
