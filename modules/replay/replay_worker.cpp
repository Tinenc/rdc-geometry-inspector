#include "replay_dynlink.hpp"
#include "module.hpp"
#include "capture_decode.hpp"
#include "capture_view.hpp"
#include "pipestate.inl"

// pipestate.inl references ToStr(uint32_t) and ToStr(ResultCode) in unused helpers.
template <> rdcstr DoStringise<uint32_t>(const uint32_t &el) { return rdcstr(std::to_string(el).c_str()); }
template <> rdcstr DoStringise<ResultCode>(const ResultCode &el) { return rdcstr(std::to_string((int)el).c_str()); }

#include <algorithm>
#include <cmath>
#include <map>
#include <regex>
#include <set>
#include <unordered_map>
#include <unordered_set>

using namespace rdc;
using ICaptureFile = ::ICaptureFile;
using IReplayController = ::IReplayController;

static uint64_t rid(ResourceId r) { uint64_t v; memcpy(&v, &r, 8); return v; }
static ResourceId mkid(uint64_t v) { ResourceId r; memcpy(&r, &v, 8); return r; }
static void require(bool x, const std::string &msg) { if (!x) throw std::runtime_error(msg); }

REPLAY_PROGRAM_MARKER()

static const CaptureLayout *recognise(const ShaderReflection *r, std::string *digest = nullptr);

struct Export {
    std::string out, capture;
    bool axesOnly = false, wire = false, drawMode = false;
    uint32_t drawEvent = 0;
    Json meta;
    std::map<uint32_t, Json::Value> eventCatalog;
    void remember(IReplayController *c, uint32_t eid, bool dispatch = false, bool mesh = false) {
        if (eventCatalog.contains(eid)) return;
        auto &ps = c->GetPipelineState();
        auto entry = Json::obj();
        std::string shader;
        auto add = [&](ShaderStage stage, const char *label) {
            if (!rid(ps.GetShader(stage))) return;
            auto refl = ps.GetShaderReflection(stage);
            std::string name = refl ? refl->entryPoint.c_str() : "";
            if (!shader.empty()) shader += " | ";
            shader += label;
            shader += ": ";
            shader += name.empty() ? "(entry point unavailable)" : name;
        };
        if (dispatch) add(ShaderStage::Compute, "CS");
        else {
            if (mesh) add(ShaderStage::Mesh, "MS");
            else add(ShaderStage::Vertex, "VS");
            add(ShaderStage::Pixel, "PS");
        }
        jset(entry, "eid", Json::num(eid));
        jset(entry, "kind", Json::str(dispatch ? "Dispatch" : "Draw"));
        jset(entry, "shader", Json::str(shader.empty() ? "(not recorded)" : shader));
        eventCatalog.emplace(eid, std::move(entry));
    }
    std::string logPath;
    std::ofstream log;
    explicit Export(const Json &q)
        : out(q.root.string("out")), capture(q.root.string("capture")),
          axesOnly(q.root.boolean("axesOnly")), wire(q.root.boolean("wire")),
          drawMode(q.root.boolean("drawMode")), drawEvent(uint32_t(q.root.number("drawEvent", 0))),
          logPath(os::join(out, axesOnly ? "axes-replay.log" : "replay.log")) {
        meta.root = Json::obj();
        jset(meta.root, "profile", Json::str("rgb-only"));
        jset(meta.root, "frame", Json::num(0));
        log.open(os::path(logPath), std::ios::trunc);
    }
    void line(const std::string &s) { log << s << std::endl; }
    void record() {
        auto list = Json::arr();
        for (const auto &kv : eventCatalog) jpush(list, kv.second);
        jset(meta.root, "rasterEvents", std::move(list));
        os::write_text(os::join(out, "replay.json"), meta.dump(2));
    }
    static void require(bool x, const std::string &msg) { if (!x) throw std::runtime_error(msg); }
    static void write(const std::string &name, const std::vector<uint8_t> &b) { os::write_file(name, b.data(), b.size()); }
    static void write(const std::string &name, const bytebuf &b) { os::write_file(name, b.data(), b.size()); }
    void store_world_axes(IReplayController *c) {
        auto &ps = c->GetPipelineState();
        auto vb = ps.GetConstantBlock(ShaderStage::Pixel, 1, 0).descriptor;
        auto b = c->GetBufferData(vb.resource, vb.byteOffset, 512);
        require(b.size() >= 512, "short camera basis");
        auto f = [&](size_t off, size_t i) { float v; memcpy(&v, b.data() + off + 4 * i, 4); return v; };
        float VP[16], V[16], I[16], P[16];
        for (int i = 0; i < 16; ++i) { VP[i] = f(0, i); V[i] = f(192, i); I[i] = f(256, i); P[i] = f(448, i); }
        for (auto x : VP) require(std::isfinite(x), "non-finite VP");
        for (auto x : V) require(std::isfinite(x), "non-finite V");
        for (auto x : I) require(std::isfinite(x), "non-finite I");
        for (auto x : P) require(std::isfinite(x), "non-finite P");
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                double s = 0; for (int k = 0; k < 3; ++k) s += V[i * 4 + k] * V[j * 4 + k];
                require(std::abs(s - (i == j)) < .002 && std::abs(V[i * 4 + j] - I[j * 4 + i]) < .002, "view basis check");
            }
            for (int j = 0; j < 4; ++j) {
                double s = 0; for (int k = 0; k < 4; ++k) s += V[i * 4 + k] * P[4 * k + j];
                require(std::abs(s - VP[i * 4 + j]) < .001 * std::max(1.0, std::abs(s)), "view projection mismatch");
            }
        }
        float expected[6] = {P[0], P[5], P[8], P[9], P[10], P[14]};
        auto cam = os::read_file(os::join(out, "camera.bin"));
        require(cam.size() == 24 && memcmp(cam.data(), expected, 24) == 0, "cached projection mismatch");
        std::vector<uint8_t> raw(36);
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) memcpy(raw.data() + 4 * (i * 3 + j), &V[4 * i + j], 4);
        auto tmp = os::join(out, "world-axes.tmp");
        write(tmp, raw);
        if (!os::rename_replace(tmp, os::join(out, "world-axes.bin"))) throw std::runtime_error("world-axes publish");
    }
    void axes_only(IReplayController *c) {
        auto m = Json::parse(os::read_text(os::join(out, "manifest.json")));
        require(layoutFor(m.root.string("profile")) != nullptr && (uint32_t)m.root.number("frame") == c->GetFrameInfo().frameNumber,
                "cached capture profile");
        c->SetFrameEvent((uint32_t)m.root.number("depthEvent"), false);
        auto r = c->GetPipelineState().GetShaderReflection(ShaderStage::Pixel);
        require(recognise(r) == layoutFor(m.root.string("profile")), "unconfirmed camera layout");
        store_world_axes(c);
    }
};

static void walk_actions(const rdcarray<ActionDescription> &list, std::map<uint32_t, const ActionDescription *> &out) {
    for (auto &a : list) { out[a.eventId] = &a; walk_actions(a.children, out); }
}

static std::string fmt_name(const TextureDescription &t) {
    std::string s = t.format.Name().c_str();
    s.erase(std::remove(s.begin(), s.end(), '_'), s.end());
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)toupper(c); });
    return s;
}

static const CaptureLayout *recognise(const ShaderReflection *r, std::string *digest) {
    if (!r || r->rawBytes.size() < 32) return nullptr;
    const auto &b = r->rawBytes;
    auto word = [&](size_t n) { uint32_t v; memcpy(&v, b.data() + n, 4); return v; };
    if (memcmp(b.data(), "DXBC", 4)) return nullptr;
    uint32_t count = word(28);
    if (count > (b.size() - 32) / 4) return nullptr;
    for (uint32_t i = 0; i < count; i++) {
        size_t o = word(32 + 4 * i);
        if (o > b.size() || b.size() - o < 28 || memcmp(b.data() + o, "HASH", 4) || word(o + 4) != 20) continue;
        if (digest) {
            static constexpr char hex[] = "0123456789abcdef";
            digest->clear();
            for (unsigned j = 0; j < 16; ++j) { auto v = b[o + 12 + j]; digest->push_back(hex[v >> 4]); digest->push_back(hex[v & 15]); }
        }
        for (auto p : {&gowLayout, &pbzLayout}) if (!memcmp(b.data() + o + 12, p->hash.data(), 16)) return p;
    }
    return nullptr;
}

static void export_generic_meshes(Export &e, IReplayController *c,
                                  const std::map<uint32_t, const ActionDescription *> &actions) {
    std::vector<uint32_t> draws;
    for (auto &[id, a] : actions) {
        if ((a->flags & ActionFlags::Drawcall) && a->numIndices >= 3 && a->numIndices % 3 == 0 &&
            !(a->flags & ActionFlags::MeshDispatch) && !(a->flags & ActionFlags::Dispatch)) {
            if (!e.drawEvent && a->numIndices == 3 && a->numInstances <= 1) continue;
            if (!e.drawEvent || e.drawEvent == id) draws.push_back(id);
        }
    }
    std::sort(draws.begin(), draws.end());
    jset(e.meta.root, "genericCandidates", Json::num(double(draws.size())));
    e.line("Generic draw candidates " + std::to_string(draws.size()));
    size_t total = 0;
    uint32_t exported = 0;
    for (uint32_t eid : draws) {
        if (exported >= 512 || total >= 512ull * 1024 * 1024) { e.line("Generic export limit"); break; }
        try {
            c->SetFrameEvent(eid, false);
            auto m = c->GetPostVSData(0, 0, MeshDataStage::VSOut);
            if (!(m.numIndices > 0 && m.numIndices <= 4000000 && m.topology == Topology::TriangleList &&
                  m.numIndices % 3 == 0 && m.vertexByteStride >= 16)) continue;
            auto v = c->GetPipelineState().GetViewport(0);
            std::vector<uint32_t> inds(m.numIndices);
            if (m.indexByteStride == 2 || m.indexByteStride == 4) {
                auto ib = c->GetBufferData(m.indexResourceId, m.indexByteOffset, uint64_t(m.numIndices) * m.indexByteStride);
                if (ib.size() < uint64_t(m.numIndices) * m.indexByteStride) continue;
                for (uint32_t i = 0; i < m.numIndices; ++i) {
                    uint32_t x = m.indexByteStride == 2 ? *(uint16_t *)(ib.data() + i * 2) : *(uint32_t *)(ib.data() + i * 4);
                    inds[i] = x + m.baseVertex;
                }
            } else {
                for (uint32_t i = 0; i < m.numIndices; ++i) inds[i] = i + m.baseVertex;
            }
            uint32_t n = *std::max_element(inds.begin(), inds.end()) + 1;
            if (!n || n > 2000000 || uint64_t(n) * m.vertexByteStride > 128ull * 1024 * 1024) continue;
            auto vb = c->GetBufferData(m.vertexResourceId, m.vertexByteOffset, uint64_t(n) * m.vertexByteStride);
            if (vb.size() < uint64_t(n - 1) * m.vertexByteStride + 16) continue;
            if (total + 24 + uint64_t(n) * 16 + inds.size() * 4 > (512ull << 20)) continue;
            struct Head { uint32_t n, ni; float x, y, w, h; } head{n, (uint32_t)inds.size(), v.x, v.y, v.width, v.height};
            std::vector<uint8_t> blob;
            blob.reserve(24 + 16ull * n + 4ull * inds.size());
            blob.insert(blob.end(), (uint8_t *)&head, (uint8_t *)&head + sizeof head);
            for (uint32_t i = 0; i < n; ++i) blob.insert(blob.end(), vb.data() + i * m.vertexByteStride, vb.data() + i * m.vertexByteStride + 16);
            blob.insert(blob.end(), (uint8_t *)inds.data(), (uint8_t *)inds.data() + 4 * inds.size());
            Export::write(os::join(e.out, "gmesh_" + std::to_string(eid) + ".bin"), blob);
            e.remember(c, eid);
            total += blob.size();
            ++exported;
        } catch (...) { e.line("Generic mesh skipped " + std::to_string(eid)); }
    }
    if (e.drawEvent && !exported) e.line("Requested EID has no supported VSOut triangle list");
    jset(e.meta.root, "genericMeshes", Json::num(exported));
    e.record();
    e.line("Generic meshes exported " + std::to_string(exported));
}

static bool exportRasterVS(Export &e, IReplayController *c, const ActionDescription &a,
                           ResourceId visibility, CaptureView view, size_t &total) {
    const auto &ps = c->GetPipelineState();
    const auto *vs = ps.GetShaderReflection(ShaderStage::Vertex), *frag = ps.GetShaderReflection(ShaderStage::Pixel);
    if (!vs || !frag || vs->entryPoint != "HWRasterizeVS" || frag->entryPoint != "HWRasterizePS" ||
        ps.GetShader(ShaderStage::Geometry) != ResourceId() || ps.GetShader(ShaderStage::Hull) != ResourceId()) return false;
    bool writes = false;
    for (auto &u : ps.GetReadWriteResources(ShaderStage::Pixel)) if (u.descriptor.resource == visibility) writes = true;
    if (!writes || !a.numInstances || a.numIndices % 3 || (a.flags & ActionFlags::Indexed)) return false;
    auto isKey = [](const SigParameter &s) {
        return os::lower(s.semanticName.c_str()) == "texcoord" &&
               s.semanticIndex == 1 && s.compCount == 4 && s.varType == VarType::UInt;
    };
    uint32_t stride = 0; bool pos = false, key = false, first = true, input = false;
    for (auto &s : vs->outputSignature) {
        if (s.varType != VarType::Float && s.varType != VarType::UInt && s.varType != VarType::SInt) return false;
        stride += 4 * s.compCount;
        if (s.systemValue == ShaderBuiltin::Position) { pos = s.varType == VarType::Float && s.compCount == 4; continue; }
        if (first) { key = isKey(s); first = false; }
    }
    for (auto &s : frag->inputSignature) if (isKey(s)) input = true;
    if (!pos || !key || !input || stride < 32) return false;
    uint64_t n = uint64_t(a.numIndices) * a.numInstances, bytes = n * stride;
    if (!n || n > 4000000 || bytes > (256ull << 20) || total + 24 + n * 20 + n / 3 * 4 > (768ull << 20)) return false;
    auto m = c->GetPostVSData(0, 0, MeshDataStage::VSOut);
    if (m.topology != Topology::TriangleList || m.numIndices != a.numIndices || !rid(m.vertexResourceId) ||
        rid(m.indexResourceId) || m.vertexByteStride != stride || m.vertexByteSize < bytes) return false;
    if (a.numInstances > 1) {
        auto last = c->GetPostVSData(a.numInstances - 1, 0, MeshDataStage::VSOut);
        if (last.vertexResourceId != m.vertexResourceId || last.numIndices != m.numIndices || last.vertexByteStride != stride ||
            last.vertexByteOffset != m.vertexByteOffset + (n - a.numIndices) * stride) return false;
    }
    auto vb = c->GetBufferData(m.vertexResourceId, m.vertexByteOffset, bytes);
    if (vb.size() != bytes) return false;
    auto v = ps.GetViewport(0);
    struct Head { uint32_t nv, ni; float x, y, w, h; } head{uint32_t(n), uint32_t(n), view.localX(v.x), view.localY(v.y), v.width, v.height};
    std::vector<uint8_t> blob(sizeof(head) + 20 * n);
    std::vector<uint32_t> keys(n / 3);
    memcpy(blob.data(), &head, sizeof(head));
    auto *verts = blob.data() + sizeof(head), *ix = verts + n * 16;
    for (uint32_t i = 0; i < n; i++) {
        const auto *src = vb.data() + uint64_t(i) * stride;
        memcpy(verts + 16ull * i, src, 16);
        memcpy(ix + 4ull * i, &i, 4);
        uint32_t k; memcpy(&k, src + 16, 4);
        if (i % 3 == 0) keys[i / 3] = k; else if (k != keys[i / 3]) keys[i / 3] = 0;
    }
    auto stem = os::join(e.out, "hw_" + std::to_string(a.eventId));
    Export::write(stem + ".bin", blob);
    os::write_file(stem + ".keys", keys.data(), keys.size() * 4);
    total += blob.size() + keys.size() * 4;
    return true;
}

#include "main_camera_draws.hpp"
#include "visibility_events.hpp"
#include "d3d12_depth_scene.hpp"

static void extract(Export &e, IReplayController *c) {
    std::map<uint32_t, const ActionDescription *> actions;
    walk_actions(c->GetRootActions(), actions);

    std::map<std::string, std::set<std::string>> maps;
    static const std::regex marker(R"(RDC_MESH ([0-9]{1,10}) (/(?:Game|Engine)/[^\x00-\x1f]+))");
    for (auto &[id, a] : actions) {
        if (!(a->flags & (ActionFlags::PushMarker | ActionFlags::SetMarker))) continue;
        std::string name = a->customName.c_str();
        std::smatch m;
        if (std::regex_match(name, m, marker)) maps[m[1].str()].insert(m[2].str());
    }
    auto mm = Json::obj();
    for (auto &[k, v] : maps) {
        auto a = Json::arr();
        for (auto &s : v) jpush(a, Json::str(s));
        jset(mm, k, std::move(a));
    }
    jset(e.meta.root, "markerMap", std::move(mm));
    e.record();

    std::map<ResourceId, const TextureDescription *> textures;
    for (auto &t : c->GetTextures()) textures[t.resourceId] = &t;
    jset(e.meta.root, "frame", Json::num(c->GetFrameInfo().frameNumber));

    std::vector<const TextureDescription *> candidates;
    for (auto &[id, t] : textures)
        if (fmt_name(*t) == "R32G32UINT" && t->width >= 32 && t->height >= 32 && t->arraysize == 1) candidates.push_back(t);
    std::string line = "R32G32_UINT surfaces";
    for (auto t : candidates) line += " (" + std::to_string(rid(t->resourceId)) + "," + std::to_string(t->width) + "," + std::to_string(t->height) + ")";
    e.line(line);

    double thumb[2] = {16, 9};
    if (e.meta.root.has("thumbDims")) {
        auto &a = e.meta.root.array("thumbDims");
        if (a.size() == 2) { thumb[0] = a[0].num; thumb[1] = a[1].num; }
    }
    std::sort(candidates.begin(), candidates.end(), [&](auto a, auto b) {
        bool ka = std::abs(double(a->width) / a->height - thumb[0] / thumb[1]) > .05;
        bool kb = std::abs(double(b->width) / b->height - thumb[0] / thumb[1]) > .05;
        if (ka != kb) return kb;
        return a->width * a->height > b->width * b->height;
    });

    const CaptureLayout *layout = nullptr;
    const TextureDescription *surface = nullptr;
    uint32_t renderEid = 0;
    for (auto t : candidates) {
        if (e.drawMode) break;
        if (std::abs(double(t->width) / t->height / (thumb[0] / thumb[1]) - 1) > .08) continue;
        if (surface && (t->width != surface->width || t->height != surface->height)) continue;
        std::set<uint32_t> draws;
        auto usages = c->GetUsage(t->resourceId);
        for (auto &u : usages) {
            auto it = actions.find(u.eventId);
            if (u.usage == ResourceUsage::PS_Resource && it != actions.end() &&
                (it->second->flags & ActionFlags::Drawcall) && it->second->numIndices == 3) draws.insert(u.eventId);
        }
        e.line("find EmitSceneDepthPS " + std::to_string(rid(t->resourceId)) + " " + std::to_string(draws.size()));
        for (uint32_t eid : draws) {
            c->SetFrameEvent(eid, false);
            auto &ps = c->GetPipelineState();
            std::string shaderHash = "(no HASH chunk)";
            auto r = ps.GetShaderReflection(ShaderStage::Pixel);
            auto match = recognise(r, &shaderHash);
            if (!match) { e.line("Unverified shader at EID " + std::to_string(eid) + "; shader=" + shaderHash + "; no known layout hash"); continue; }
            std::map<uint32_t, Descriptor> slots;
            for (auto &u : ps.GetReadOnlyResources(ShaderStage::Pixel)) {
                if (u.access.index >= r->readOnlyResources.size()) continue;
                auto &bind = r->readOnlyResources[u.access.index];
                if (bind.fixedBindSetOrSpace == 0) slots[bind.fixedBindNumber] = u.descriptor;
            }
            if (slots.count(12) && slots.count(match->clusterSlot) && slots.count(0) && slots.count(2) && slots[12].resource == t->resourceId) {
                if (surface && t->resourceId != surface->resourceId) {
                    jset(e.meta.root, "geometryWarning", Json::str("Multiple full-size visibility surfaces matched; view selection is ambiguous."));
                    e.line("Multiple full-size visibility surfaces matched; view selection is ambiguous.");
                    surface = nullptr;
                    break;
                }
                surface = t;
                renderEid = eid;
                layout = match;
                e.line("Depth candidate EID " + std::to_string(eid) + "; shader=" + shaderHash);
                break;
            }
        }
        if (e.meta.root.has("geometryWarning")) break;
    }

    CaptureView view{};
    Descriptor clusterTable{};
    if (surface) try {
        c->SetFrameEvent(renderEid, true);
        auto &ps = c->GetPipelineState();
        auto r = ps.GetShaderReflection(ShaderStage::Pixel);
        auto vp = ps.GetViewport(0);
        auto sc = ps.GetScissor(0);
        double rgbW = 0, rgbH = 0;
        if (e.meta.root.array("thumbDims").size() == 2) { rgbW = thumb[0]; rgbH = thumb[1]; }
        else for (auto &[id, a] : actions) if ((a->flags & ActionFlags::Present) && textures.count(a->copyDestination)) {
            auto t = textures.at(a->copyDestination); rgbW = t->width; rgbH = t->height;
        }
        view = depthView(surface->width, surface->height, vp.x, vp.y, vp.width, vp.height,
                         sc.enabled, sc.x, sc.y, sc.width, sc.height, rgbW, rgbH);
        for (auto &u : ps.GetReadOnlyResources(ShaderStage::Pixel)) {
            if (u.access.index >= r->readOnlyResources.size()) continue;
            auto &bind = r->readOnlyResources[u.access.index];
            uint32_t s = bind.fixedBindNumber;
            auto &d = u.descriptor;
            if (bind.fixedBindSetOrSpace != 0 || (s != 12 && s != layout->clusterSlot && s != 0 && s != 2)) continue;
            if (s == layout->clusterSlot) clusterTable = d;
            if (s == 12) Export::require(d.resource == surface->resourceId, "visibility binding changed");
            auto data = s == 12 ? c->GetTextureData(d.resource, Subresource()) : c->GetBufferData(d.resource, d.byteOffset, d.byteSize);
            auto file = os::join(e.out, "t" + std::to_string(s) + ".bin");
            if (s == 12 && !view.full(surface->width, surface->height)) {
                std::span<const uint8_t> bytes{data.data(), data.size()};
                if (otherVisiblePixels(bytes, surface->width, surface->height, view)) {
                    view = {0, 0, surface->width, surface->height};
                    e.line("Other visible geometry outside depth viewport: preserving whole surface");
                    Export::write(file, data);
                } else Export::write(file, cropVisibility(bytes, surface->width, surface->height, view));
            } else Export::write(file, data);
            e.line("slot " + std::to_string(s) + " " + std::to_string(data.size()));
        }
        auto b = ps.GetConstantBlock(ShaderStage::Pixel, 2, 0).descriptor;
        Export::write(os::join(e.out, "b2.bin"), c->GetBufferData(b.resource, b.byteOffset, 364));
        auto checked = decode(e.out, view.w, view.h, *layout);
        auto rect = Json::obj();
        jset(rect, "sourceWidth", Json::num(surface->width)); jset(rect, "sourceHeight", Json::num(surface->height));
        jset(rect, "x", Json::num(view.x)); jset(rect, "y", Json::num(view.y));
        jset(rect, "width", Json::num(view.w)); jset(rect, "height", Json::num(view.h));
        jset(e.meta.root, "visibilityView", std::move(rect));
        e.line("Geometry viewport " + std::to_string(view.x) + "," + std::to_string(view.y) + " " +
               std::to_string(view.w) + "x" + std::to_string(view.h) + " in " + std::to_string(surface->width) + "x" + std::to_string(surface->height));
        e.line(std::string("Validated ") + layout->profile + " at EID " + std::to_string(renderEid) + "; instances=" + std::to_string(checked.rows.size()) + " meshes=" + std::to_string(checked.resources));
        try {
            auto vb = ps.GetConstantBlock(ShaderStage::Pixel, 1, 0).descriptor;
            auto mat = c->GetBufferData(vb.resource, vb.byteOffset + 448, 64);
            Export::require(mat.size() >= 64, "short projection");
            float m[16]; memcpy(m, mat.data(), 64);
            static const int zeros[] = {1, 2, 3, 4, 6, 7, 12, 13, 15};
            bool good = m[0] > .01 && m[5] > .01 && std::abs(m[11] - 1) < 1e-5 && m[14] > 0;
            for (int i : zeros) good &= std::abs(m[i]) < 1e-5;
            if (good) {
                float six[6] = {m[0], m[5], m[8], m[9], m[10], m[14]};
                std::vector<uint8_t> cam(24); memcpy(cam.data(), six, 24);
                Export::write(os::join(e.out, "camera.bin"), cam);
                e.store_world_axes(c);
            }
        } catch (...) { e.line("camera or world axes unavailable"); }
        auto evidence = Json::obj();
        std::string hash; recognise(r, &hash);
        jset(evidence, "hash", Json::str(hash));
        jset(evidence, "clusterSlot", Json::num(layout->clusterSlot));
        jset(evidence, "clusterRecordBytes", Json::num(layout->clusterWords * 4));
        jset(evidence, "primitiveFloat4s", Json::num(layout->primitiveFloat4s));
        jset(evidence, "status", Json::str("known-shader+bindings+validated-rows"));
        jset(e.meta.root, "layoutEvidence", std::move(evidence));
        jset(e.meta.root, "profile", Json::str(layout->profile));
        auto g = Json::arr(); jpush(g, Json::num(view.w)); jpush(g, Json::num(view.h));
        jset(e.meta.root, "geometry", std::move(g));
        jset(e.meta.root, "depthEvent", Json::num(renderEid));
        jset(e.meta.root, "visibilityResource", Json::num((double)rid(surface->resourceId)));
        e.record();
    } catch (const std::exception &ex) {
        e.line(std::string("Visibility rejected: ") + ex.what());
        jset(e.meta.root, "geometryWarning", Json::str(std::string("Visibility layout rejected: ") + ex.what()));
        surface = nullptr;
    }

    if (!surface) {
        bool d3d12SceneOK = false;
        if (!e.drawMode) {
            try {
                d3d12SceneOK = exportD3D12DepthScene(e, c, actions, textures, thumb[0], thumb[1]);
            } catch (const std::exception &ex) {
                e.line(std::string("D3D12 depth scene failed: ") + ex.what());
            }
        }
        if (!d3d12SceneOK) {
            auto evidence = Json::obj();
            jset(evidence, "status", Json::str(e.drawMode ? "not-tested-draw-mode" : "unverified"));
            jset(evidence, "reason", Json::str(e.meta.root.string("geometryWarning", e.drawMode ? "Ordinary draws requested" : "No unique supported visibility pass with matching shader HASH and descriptors")));
            jset(e.meta.root, "layoutEvidence", std::move(evidence));
            e.line(e.drawMode ? "Ordinary draw inspection requested" : "No validated Nanite pass");
            if (e.wire || e.drawMode) export_generic_meshes(e, c, actions);
        }
    }

    if (surface) try {
        traceVisibilityEvents(e, c, actions, *surface, view, renderEid, clusterTable, *layout);
    } catch (const std::exception &ex) {
        e.line(std::string("Visibility event attribution unavailable: ") + ex.what());
        jset(e.meta.root, "eventTraceWarning", Json::str(ex.what()));
        e.record();
    }

    if (surface && os::is_file(os::join(e.out, "camera.bin"))) try {
        c->SetFrameEvent(renderEid, false);
        exportMainDraws(e, c, actions, textures, view, renderEid);
    } catch (const std::exception &ex) { e.line(std::string("Ordinary main-camera layer skipped: ") + ex.what()); }

    if (surface && e.wire) {
        std::set<uint32_t> eids, vsDraws;
        for (auto &u : c->GetUsage(surface->resourceId)) {
            auto it = actions.find(u.eventId);
            if (u.usage == ResourceUsage::PS_RWResource && u.eventId < renderEid && it != actions.end()) {
                auto &a = *it->second;
                if ((a.flags & ActionFlags::Drawcall) && !(a.flags & ActionFlags::MeshDispatch) && a.numIndices >= 3 && a.numInstances)
                    vsDraws.insert(u.eventId);
            }
            if (u.usage == ResourceUsage::PS_RWResource && u.eventId < renderEid && it != actions.end() &&
                (it->second->flags & ActionFlags::MeshDispatch)) {
                auto &d = it->second->dispatchDimension;
                if (d[0] && d[1] && d[2]) eids.insert(u.eventId);
            }
        }
        e.line("MeshOut candidates " + std::to_string(eids.size()));
        size_t total = 0;
        for (uint32_t eid : eids) {
            try {
                c->SetFrameEvent(eid, false);
                auto m = c->GetPostVSData(0, 0, MeshDataStage::MeshOut);
                auto v = c->GetPipelineState().GetViewport(0);
                if (!(m.numIndices > 0 && m.numIndices <= 16000000 && m.topology == Topology::TriangleList &&
                      (m.indexByteStride == 2 || m.indexByteStride == 4) && m.vertexByteStride >= 16 && m.numIndices % 3 == 0)) continue;
                auto ib = c->GetBufferData(m.indexResourceId, m.indexByteOffset, m.numIndices * m.indexByteStride);
                std::vector<uint32_t> inds(m.numIndices);
                for (uint32_t i = 0; i < m.numIndices; ++i) {
                    uint32_t x = m.indexByteStride == 2 ? *(uint16_t *)(ib.data() + i * 2) : *(uint32_t *)(ib.data() + i * 4);
                    inds[i] = x + m.baseVertex;
                }
                uint32_t n = *std::max_element(inds.begin(), inds.end()) + 1;
                if (n > 4000000 || uint64_t(n) * m.vertexByteStride > 256ull * 1024 * 1024 ||
                    total + uint64_t(n) * 16 + 4ull * inds.size() > 768ull * 1024 * 1024) { e.line("MeshOut export limit"); break; }
                auto vb = c->GetBufferData(m.vertexResourceId, m.vertexByteOffset, uint64_t(n) * m.vertexByteStride);
                if (vb.size() < (n - 1) * m.vertexByteStride + 16) continue;
                std::vector<uint8_t> blob;
                struct Head { uint32_t n, ni; float x, y, w, h; } head{n, (uint32_t)inds.size(), view.localX(v.x), view.localY(v.y), v.width, v.height};
                blob.insert(blob.end(), (uint8_t *)&head, (uint8_t *)&head + sizeof head);
                for (uint32_t i = 0; i < n; ++i) blob.insert(blob.end(), vb.data() + i * m.vertexByteStride, vb.data() + i * m.vertexByteStride + 16);
                blob.insert(blob.end(), (uint8_t *)inds.data(), (uint8_t *)inds.data() + 4 * inds.size());
                Export::write(os::join(e.out, "hw_" + std::to_string(eid) + ".bin"), blob);
                auto &ps = c->GetPipelineState();
                auto ms = ps.GetShaderReflection(ShaderStage::Mesh), frag = ps.GetShaderReflection(ShaderStage::Pixel);
                bool sig = false;
                if (ms) for (auto &o : ms->outputSignature)
                    if (os::lower(o.semanticName.c_str()) == "texcoord" && o.semanticIndex == 1 && o.compCount == 4 && o.varType == VarType::UInt) sig = true;
                if (ms && frag && ms->entryPoint == "HWRasterizeMS" && frag->entryPoint == "HWRasterizePS" && sig && m.perPrimitiveStride >= 16) {
                    uint32_t prims = (uint32_t)inds.size() / 3; uint32_t nvout = 0;
                    for (auto &x : m.meshletSizes) nvout += x.numVertices;
                    uint64_t offset = m.vertexByteOffset + uint64_t(nvout) * m.vertexByteStride;
                    if (m.indexResourceId == m.vertexResourceId && offset + uint64_t(prims) * m.perPrimitiveStride <= m.indexByteOffset &&
                        m.indexByteOffset - offset - uint64_t(prims) * m.perPrimitiveStride < 16) {
                        auto p = c->GetBufferData(m.vertexResourceId, offset, uint64_t(prims) * m.perPrimitiveStride);
                        if (p.size() == uint64_t(prims) * m.perPrimitiveStride) {
                            std::vector<uint8_t> keys(prims * 4);
                            for (uint32_t j = 0; j < 4; ++j) for (uint32_t k = 0; k < prims; ++k) keys[k * 4 + j] = p[k * m.perPrimitiveStride + j];
                            Export::write(os::join(e.out, "hw_" + std::to_string(eid) + ".keys"), keys);
                        }
                    }
                }
                e.remember(c, eid, false, true);
                total += uint64_t(n) * 16 + 4ull * inds.size();
            } catch (...) { e.line("MeshOut skipped " + std::to_string(eid)); }
        }
        uint32_t exported = 0;
        for (auto eid : vsDraws) {
            if (total >= (768ull << 20)) break;
            try {
                c->SetFrameEvent(eid, false);
                if (exportRasterVS(e, c, *actions.at(eid), surface->resourceId, view, total)) { e.remember(c, eid); ++exported; }
            } catch (const std::exception &ex) { e.line("VS raster EID " + std::to_string(eid) + " skipped: " + ex.what()); }
        }
        e.line("Instanced VS raster draws exported " + std::to_string(exported) + " / " + std::to_string(vsDraws.size()));
    }

    // Present image
    std::vector<const ActionDescription *> presents;
    for (auto &[id, a] : actions) if ((a->flags & ActionFlags::Present) && textures.count(a->copyDestination)) presents.push_back(a);
    if (!presents.empty()) {
        auto a = *std::max_element(presents.begin(), presents.end(), [](auto x, auto y) { return x->eventId < y->eventId; });
        auto t = textures.at(a->copyDestination);
        try {
            std::vector<const ActionDescription *> copies;
            for (auto &[id, x] : actions) if (x->eventId < a->eventId && x->copyDestination == t->resourceId &&
                                              (x->flags & (ActionFlags::Copy | ActionFlags::Resolve))) copies.push_back(x);
            uint32_t writeEid = a->eventId;
            if (!copies.empty()) writeEid = (*std::max_element(copies.begin(), copies.end(), [](auto x, auto y) { return x->eventId < y->eventId; }))->eventId;
            else {
                uint32_t best = 0;
                auto usages = c->GetUsage(t->resourceId);
                for (auto &u : usages) if (u.eventId < a->eventId) best = std::max(best, u.eventId);
                if (best) writeEid = best;
            }
            c->SetFrameEvent(writeEid, true);
            e.line("Backbuffer " + std::to_string(a->eventId) + " " + std::to_string(writeEid) + " " + std::to_string(rid(t->resourceId)));
            if (fmt_name(*t) == "R10G10B10A2UNORM") {
                auto blob = c->GetTextureData(t->resourceId, Subresource());
                Export::require(blob.size() == 4ull * t->width * t->height, "backbuffer stride");
                Export::write(os::join(e.out, "back.rgb10"), blob);
            } else {
                TextureSave s; s.resourceId = t->resourceId; s.destType = FileType::PNG;
                auto ret = c->SaveTexture(s, rdcstr(os::join(e.out, "back.png").c_str()));
                Export::require(ret.OK(), "SaveTexture failed");
            }
            auto d = Json::arr(); jpush(d, Json::num(t->width)); jpush(d, Json::num(t->height));
            jset(e.meta.root, "back", std::move(d));
            jset(e.meta.root, "presentEvent", Json::num(a->eventId));
            e.record();
        } catch (...) {
            jset(e.meta.root, "backbufferWarning", Json::str("Present image unreadable; using the captured RGB preview."));
            e.line("Backbuffer failed");
        }
    }
}

static IReplayController *open_with_retries(Export &e, ICaptureFile *cap, std::string &lastError) {
    std::vector<std::pair<std::string, ReplayOptions>> attempts;
    attempts.emplace_back("default", ReplayOptions{});
    rdcarray<GPUDevice> gpus;
    try { gpus = cap->GetAvailableGPUs(); } catch (...) {}
    std::vector<GPUDevice> hwGpus;
    for (auto &g : gpus) {
        if (g.vendor != GPUVendor::Software) hwGpus.push_back(g);
    }
    const auto &pool = hwGpus.empty() ? std::vector<GPUDevice>(gpus.begin(), gpus.end()) : hwGpus;
    for (auto &g : pool) {
        ReplayOptions o;
        o.forceGPUVendor = g.vendor;
        o.forceGPUDeviceID = g.deviceID;
        o.forceGPUDriverName = g.driver;
        attempts.emplace_back("GPU " + std::string(g.name.c_str()), o);
    }
    std::string allErrors;
    for (auto &[label, opts] : attempts) {
        auto r = cap->OpenCapture(opts, nullptr);
        if (r.first.OK() && r.second) {
            e.line("OpenCapture succeeded: " + label);
            return r.second;
        }
        std::string msg = r.first.Message().c_str();
        e.line("OpenCapture [" + label + "] failed: " + msg);
        if (!allErrors.empty()) allErrors += " | ";
        allErrors += "[" + label + "] " + msg;
    }
    lastError = allErrors;
    return nullptr;
}

static Json::Value run_replay_export(const Json &q, const std::wstring &dllPath) {
    Export e(q);
    e.line("Replay export " + e.capture);
    e.line("Replay backend DLL: " + os::utf8(dllPath));
    e.line(std::string("Worker preloaded modules: d3d12.dll=") +
           (rdc::dynlink::api().d3d12Preloaded ? "1" : "0") +
           " D3D12Core.dll=" + (rdc::dynlink::api().d3d12CorePreloaded ? "1" : "0"));

    GlobalEnvironment genv;
    RENDERDOC_InitialiseReplay(genv, rdcarray<rdcstr>{});
    struct Guard { ~Guard() { RENDERDOC_ShutdownReplay(); } } guard;

    ICaptureFile *cap = RENDERDOC_OpenCaptureFile();
    if (!cap) throw std::runtime_error("RENDERDOC_OpenCaptureFile");
    auto st = cap->OpenFile(rdcstr(e.capture.c_str()), rdcstr{}, nullptr);
    Export::require(st.OK(), "OpenFile failed");

    if (e.axesOnly) {
        std::string lastError;
        auto *c = open_with_retries(e, cap, lastError);
        Export::require(c != nullptr, "OpenCapture failed: " + lastError);
        e.axes_only(c);
    } else {
        auto t = cap->GetThumbnail(FileType::PNG, 0);
        if (t.width && t.height && !t.data.empty()) {
            auto d = Json::arr(); jpush(d, Json::num(t.width)); jpush(d, Json::num(t.height));
            jset(e.meta.root, "thumbDims", std::move(d));
            Export::write(os::join(e.out, "capture.png"), t.data);
        }
        e.record();
        try {
            std::string lastError;
            auto *c = open_with_retries(e, cap, lastError);
            if (!c) throw std::runtime_error("OpenCapture failed: " + lastError);
            extract(e, c);
        } catch (const std::exception &ex) {
            jset(e.meta.root, "replayWarning", Json::str(ex.what()));
            jset(e.meta.root, "replayDiagnostics", Json::str("RenderDoc replay failed; only the embedded RGB thumbnail is available. " + std::string(ex.what())));
            e.line(std::string("Replay warning: ") + ex.what());
        }
        e.record();
    }
    cap->Shutdown();
    Json::Value v = Json::obj();
    jset(v, "ok", Json::boolean_(true));
    jset(v, "meta", e.meta.root);
    return v;
}

int wmain(int argc, wchar_t **argv) {
    std::wstring dllPath, reqPath, resPath;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::wstring k = argv[i];
        if (k == L"--dll") dllPath = argv[i + 1];
        else if (k == L"--req") reqPath = argv[i + 1];
        else if (k == L"--res") resPath = argv[i + 1];
    }
    try {
        if (dllPath.empty() || reqPath.empty() || resPath.empty())
            throw std::runtime_error("Usage: worker --dll <replay.dll> --req <req.json> --res <res.json>");
        rdc::dynlink::load_replay_library(dllPath);
        auto q = Json::parse(os::read_text(os::utf8(reqPath)));
        Json out;
        out.root = run_replay_export(q, dllPath);
        os::write_text(os::utf8(resPath), out.dump(2));
        return 0;
    } catch (const std::exception &ex) {
        if (!resPath.empty()) {
            Json err;
            jset(err.root, "ok", Json::boolean_(false));
            jset(err.root, "error", Json::str(ex.what()));
            try { os::write_text(os::utf8(resPath), err.dump(2)); } catch (...) {}
        }
        return 1;
    }
}
