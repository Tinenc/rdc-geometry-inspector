#pragma once
// Generic D3D12 main-depth 3D scene and per-pixel Draw EID provenance exporter.
// Produces profile "d3d12-depth-v1" compatible with importer.cpp and selection3d.hpp
// without hardcoding capture filenames, frame numbers, or event IDs.
#include "camera_solve.hpp"
#include "main_draw.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <unordered_map>
#include <vector>

namespace rdc::d3d12_scene {

struct DepthFormatInfo {
    enum Kind { None, F32, D32S8, D24S8, D16 } kind = None;
    uint32_t stride = 0;
};

inline DepthFormatInfo classifyDepthFormat(const std::string &fmt) {
    if (fmt == "D32S8" || fmt == "D32FLOATS8X24UINT" || fmt == "R32FLOATX8X24TYPELESS" ||
        fmt == "R32G8X24TYPELESS" || fmt == "D32S8TYPELESS")
        return {DepthFormatInfo::D32S8, 8};
    if (fmt == "D32FLOAT" || fmt == "D32" || fmt == "R32FLOAT" || fmt == "R32TYPELESS")
        return {DepthFormatInfo::F32, 4};
    if (fmt == "D24UNORMS8UINT" || fmt == "D24S8" || fmt == "R24UNORMX8TYPELESS" || fmt == "R24G8TYPELESS")
        return {DepthFormatInfo::D24S8, 4};
    if (fmt == "D16UNORM" || fmt == "D16" || fmt == "R16UNORM" || fmt == "R16TYPELESS")
        return {DepthFormatInfo::D16, 2};
    return {};
}

inline float decodeDepthSample(const uint8_t *src, DepthFormatInfo::Kind kind) {
    switch (kind) {
    case DepthFormatInfo::F32:
    case DepthFormatInfo::D32S8: {
        float v = 0.f;
        std::memcpy(&v, src, 4);
        return v;
    }
    case DepthFormatInfo::D24S8: {
        uint32_t v = 0;
        std::memcpy(&v, src, 4);
        return float(double(v & 0x00ffffffu) / 16777215.0);
    }
    case DepthFormatInfo::D16: {
        uint16_t v = 0;
        std::memcpy(&v, src, 2);
        return float(double(v) / 65535.0);
    }
    default:
        return 0.f;
    }
}

struct ExtractedDraw {
    uint32_t eid = 0;
    bool writesDepth = false;
    bool isMesh = false;
    float vpMinZ = 0.f, vpMaxZ = 1.f;
    std::vector<rdc::main_draw::Clip> tris; // 3 * triCount vertices
    std::vector<std::pair<float, float>> zSamples;
};

struct CBufferSnap {
    uint32_t eid = 0;
    std::vector<uint8_t> data;
};

} // namespace rdc::d3d12_scene

template <class ExportT>
static bool exportD3D12DepthScene(
    ExportT &e, IReplayController *c,
    const std::map<uint32_t, const ActionDescription *> &actions,
    const std::map<ResourceId, const TextureDescription *> &textures,
    double thumbW, double thumbH) {
    if (!c->GetD3D12PipelineState()) return false;

    double rgbW = thumbW, rgbH = thumbH;
    for (auto &[id, a] : actions) {
        if ((a->flags & ActionFlags::Present) && textures.count(a->copyDestination)) {
            auto t = textures.at(a->copyDestination);
            rgbW = t->width;
            rgbH = t->height;
        }
    }

    // 1. Group 3D draws by bound depthOut target.
    struct DrawGroup {
        const TextureDescription *tex = nullptr;
        rdc::d3d12_scene::DepthFormatInfo fmt;
        std::vector<uint32_t> eids;
        uint64_t totalIndices = 0;
    };
    std::map<ResourceId, DrawGroup> groups;
    for (auto &[eid, a] : actions) {
        if (!(a->flags & ActionFlags::Drawcall)) continue;
        if (!(a->flags & ActionFlags::MeshDispatch) && (a->numIndices < 6 || a->numIndices % 3 != 0)) continue;
        if (a->depthOut == ResourceId()) continue;
        auto it = textures.find(a->depthOut);
        if (it == textures.end()) continue;
        const TextureDescription *t = it->second;
        if (t->arraysize != 1 || t->width < 128 || t->height < 128) continue;
        auto df = rdc::d3d12_scene::classifyDepthFormat(fmt_name(*t));
        if (df.kind == rdc::d3d12_scene::DepthFormatInfo::None) continue;
        if (rgbW > 0 && rgbH > 0) {
            double ta = double(t->width) / t->height, ra = rgbW / rgbH;
            if (std::abs(ta / ra - 1.0) > 0.12) continue;
        }
        auto &g = groups[t->resourceId];
        g.tex = t;
        g.fmt = df;
        g.eids.push_back(eid);
        g.totalIndices += std::max<uint32_t>(1u, a->numIndices) * std::max<uint32_t>(1u, a->numInstances);
    }

    if (groups.empty()) {
        e.line("D3D12 depth scene: no main-aspect depth target with >=1 3D draw");
        return false;
    }

    // 2. Partition each candidate DSV into reset-bounded segments and pick the main scene segment.
    struct Segment {
        const TextureDescription *tex = nullptr;
        rdc::d3d12_scene::DepthFormatInfo fmt;
        uint32_t beginEid = 0, endEid = 0;
        std::vector<uint32_t> eids;
        uint64_t totalIndices = 0;
    };
    Segment best{};
    double bestScore = -1.0;

    for (auto &[resId, g] : groups) {
        if (g.eids.size() < 4) continue;
        std::vector<uint32_t> resets;
        for (auto &u : c->GetUsage(resId)) {
            if (u.usage == ResourceUsage::Clear || u.usage == ResourceUsage::Discard ||
                u.usage == ResourceUsage::CopyDst || u.usage == ResourceUsage::ResolveDst ||
                u.usage == ResourceUsage::CPUWrite) {
                resets.push_back(u.eventId);
            }
        }
        std::sort(resets.begin(), resets.end());
        resets.erase(std::unique(resets.begin(), resets.end()), resets.end());

        std::map<size_t, Segment> segs;
        for (uint32_t eid : g.eids) {
            auto it = std::upper_bound(resets.begin(), resets.end(), eid);
            size_t bucket = size_t(it - resets.begin());
            auto &s = segs[bucket];
            if (s.eids.empty()) {
                s.tex = g.tex;
                s.fmt = g.fmt;
                s.beginEid = (bucket > 0) ? resets[bucket - 1] : 0;
            }
            s.endEid = eid;
            s.eids.push_back(eid);
            const auto *a = actions.at(eid);
            s.totalIndices += std::max<uint32_t>(1u, a->numIndices) * std::max<uint32_t>(1u, a->numInstances);
        }

        for (auto &[b, s] : segs) {
            if (s.eids.size() < 4) continue;
            double area = double(s.tex->width) * s.tex->height;
            double score = double(s.eids.size()) * 1e6 + std::sqrt(double(s.totalIndices)) * 1e2 + std::sqrt(area);
            if (score > bestScore) {
                bestScore = score;
                best = std::move(s);
            }
        }
    }

    if (!best.tex || best.eids.size() < 4) {
        e.line("D3D12 depth scene: no segment with >=4 3D draws found");
        return false;
    }

    const TextureDescription &dsv = *best.tex;
    e.line("D3D12 depth candidate: ResourceId=" + std::to_string(rid(dsv.resourceId)) +
           " " + std::to_string(dsv.width) + "x" + std::to_string(dsv.height) +
           " fmt=" + fmt_name(dsv) + " msaa=" + std::to_string(dsv.msSamp) +
           " draws=" + std::to_string(best.eids.size()) +
           " range=[" + std::to_string(best.beginEid) + ".." + std::to_string(best.endEid) + "]");

    // 3. Probe representative draws for viewport & depth comparison convention (Reverse-Z vs Standard-Z).
    struct VpKey {
        int x, y, w, h;
        bool operator<(const VpKey &o) const {
            return std::tie(x, y, w, h) < std::tie(o.x, o.y, o.w, o.h);
        }
    };
    std::map<VpKey, size_t> vpVotes;
    std::map<VpKey, Scissor> vpScissor;
    size_t revVotes = 0, stdVotes = 0;
    uint32_t lastWritesDepthEid = 0;
    size_t probeCount = std::min<size_t>(24, best.eids.size());
    for (size_t k = 0; k < probeCount; ++k) {
        uint32_t eid = best.eids[(k * (best.eids.size() - 1)) / std::max<size_t>(1, probeCount - 1)];
        c->SetFrameEvent(eid, false);
        const auto &ps = c->GetPipelineState();
        if (ps.GetDepthTarget().resource != dsv.resourceId) continue;
        const auto &om = c->GetD3D12PipelineState()->outputMerger;
        if (!om.depthStencilState.depthEnable) continue;
        auto vp = ps.GetViewport(0);
        if (vp.width >= 64 && vp.height >= 64) {
            VpKey key{int(std::lround(vp.x)), int(std::lround(vp.y)),
                      int(std::lround(vp.width)), int(std::lround(vp.height))};
            vpVotes[key]++;
            vpScissor[key] = ps.GetScissor(0);
        }
        if (!om.depthReadOnly && om.depthStencilState.depthWrites) {
            lastWritesDepthEid = eid;
            auto fn = om.depthStencilState.depthFunction;
            if (fn == CompareFunction::Greater || fn == CompareFunction::GreaterEqual) ++revVotes;
            else if (fn == CompareFunction::Less || fn == CompareFunction::LessEqual) ++stdVotes;
        }
    }

    if (vpVotes.empty()) {
        e.line("D3D12 depth scene: no valid depth-enabled viewport in probed draws");
        return false;
    }

    VpKey bestVp{};
    size_t bestVpVotes = 0;
    for (auto &[k, cnt] : vpVotes) {
        if (cnt > bestVpVotes) { bestVpVotes = cnt; bestVp = k; }
    }
    const Scissor &bestSc = vpScissor[bestVp];
    CaptureView view = depthView(dsv.width, dsv.height, bestVp.x, bestVp.y, bestVp.w, bestVp.h,
                                 bestSc.enabled, bestSc.x, bestSc.y, bestSc.width, bestSc.height, rgbW, rgbH);
    const bool reverseZ = (revVotes >= stdVotes);
    e.line("D3D12 depth viewport=" + std::to_string(view.x) + "," + std::to_string(view.y) + " " +
           std::to_string(view.w) + "x" + std::to_string(view.h) +
           " reverseZ=" + std::string(reverseZ ? "true" : "false"));

    // 4. Snapshot final depth buffer at the end of the segment.
    auto readDepthAt = [&](uint32_t eid, std::vector<float> &outDepth, size_t &outForeground) -> bool {
        c->SetFrameEvent(eid, false);
        auto raw = c->GetTextureData(dsv.resourceId, Subresource(0, 0, 0));
        uint64_t expected = uint64_t(dsv.width) * dsv.height * best.fmt.stride;
        if (raw.size() < expected) return false;
        outDepth.resize(size_t(view.w) * view.h);
        outForeground = 0;
        for (uint32_t y = 0; y < view.h; ++y) {
            for (uint32_t x = 0; x < view.w; ++x) {
                size_t srcIdx = (size_t(view.y + y) * dsv.width + (view.x + x)) * best.fmt.stride;
                float z = rdc::d3d12_scene::decodeDepthSample(raw.data() + srcIdx, best.fmt.kind);
                if (!std::isfinite(z)) z = 0.f;
                if (!reverseZ) z = 1.0f - z;
                z = std::clamp(z, 0.f, 1.f);
                outDepth[size_t(y) * view.w + x] = z;
                if (z > 1e-6f && z < 0.999999f) ++outForeground;
            }
        }
        return outForeground > 0;
    };

    std::vector<float> finalDepth;
    size_t fgPixels = 0;
    uint32_t depthEvent = best.endEid;
    if (!readDepthAt(best.endEid, finalDepth, fgPixels)) {
        if (lastWritesDepthEid && lastWritesDepthEid != best.endEid) {
            if (readDepthAt(lastWritesDepthEid, finalDepth, fgPixels)) depthEvent = lastWritesDepthEid;
        }
    }
    if (finalDepth.empty() || fgPixels == 0) {
        e.line("D3D12 depth scene: depth snapshot had 0 foreground pixels");
        return false;
    }

    // 5. Single-pass ascending extraction of Post-VS / MeshOut triangles & representative CBuffers.
    std::vector<rdc::d3d12_scene::ExtractedDraw> draws;
    draws.reserve(std::min<size_t>(best.eids.size(), 4096));
    std::vector<rdc::d3d12_scene::CBufferSnap> cbSnaps;
    std::set<std::pair<uint64_t, uint64_t>> seenCbKeys;

    constexpr size_t kMaxTotalTris = 4000000;
    size_t totalTris = 0;
    size_t processed = 0;

    for (uint32_t eid : best.eids) {
        if (totalTris >= kMaxTotalTris) {
            e.line("D3D12 depth scene: reached total triangle cap (" + std::to_string(kMaxTotalTris) + ")");
            break;
        }
        const ActionDescription *a = actions.at(eid);
        if (!a->numInstances) continue;
        bool isMesh = bool(a->flags & ActionFlags::MeshDispatch);
        if (!isMesh && a->numIndices == 3 && a->numInstances == 1) continue;

        c->SetFrameEvent(eid, false);
        const auto &ps = c->GetPipelineState();
        auto dt = ps.GetDepthTarget();
        if (dt.resource != dsv.resourceId || dt.firstMip != 0 || dt.firstSlice != 0) continue;

        const auto &om = c->GetD3D12PipelineState()->outputMerger;
        if (!om.depthStencilState.depthEnable) continue;
        auto dfn = om.depthStencilState.depthFunction;
        if (dfn == CompareFunction::Never) continue;
        if (dfn == CompareFunction::AlwaysTrue && a->numIndices <= 6 && a->numInstances == 1) continue;
        bool writesDepth = (!om.depthReadOnly && om.depthStencilState.depthWrites);

        auto vp = ps.GetViewport(0);
        if (std::abs(vp.x - float(view.x)) > 1.5f || std::abs(vp.y - float(view.y)) > 1.5f ||
            std::abs(vp.width - float(view.w)) > 1.5f || std::abs(vp.height - float(view.h)) > 1.5f ||
            vp.maxDepth <= vp.minDepth)
            continue;

        MeshDataStage stage = isMesh
                                  ? MeshDataStage::MeshOut
                                  : ((rid(ps.GetShader(ShaderStage::Geometry)) || rid(ps.GetShader(ShaderStage::Domain)))
                                         ? MeshDataStage::GSOut
                                         : MeshDataStage::VSOut);

        MeshFormat m0;
        try {
            m0 = c->GetPostVSData(0, 0, stage);
        } catch (...) {
            continue;
        }
        if (!m0.unproject || m0.topology != Topology::TriangleList || m0.numIndices < 3 ||
            m0.numIndices % 3 != 0 || m0.vertexByteStride < 16 || !rid(m0.vertexResourceId))
            continue;
        if (m0.indexByteStride != 0 && m0.indexByteStride != 2 && m0.indexByteStride != 4) continue;
        if (m0.numIndices > 4000000) continue;

        std::vector<uint32_t> ix(m0.numIndices);
        uint32_t maxVert = 0;
        if (m0.indexByteStride == 2 || m0.indexByteStride == 4) {
            if (!rid(m0.indexResourceId)) continue;
            uint64_t ibBytes = uint64_t(m0.numIndices) * m0.indexByteStride;
            auto ib = c->GetBufferData(m0.indexResourceId, m0.indexByteOffset, ibBytes);
            if (ib.size() < ibBytes) continue;
            bool okIdx = true;
            for (uint32_t i = 0; i < m0.numIndices; ++i) {
                uint32_t k = 0;
                std::memcpy(&k, ib.data() + size_t(i) * m0.indexByteStride, m0.indexByteStride);
                int64_t v = int64_t(k) + m0.baseVertex;
                if (v < 0 || v >= 2000000) { okIdx = false; break; }
                ix[i] = uint32_t(v);
                maxVert = std::max(maxVert, ix[i] + 1);
            }
            if (!okIdx || !maxVert) continue;
        } else {
            for (uint32_t i = 0; i < m0.numIndices; ++i) {
                int64_t v = int64_t(i) + m0.baseVertex;
                if (v < 0 || v >= 2000000) { maxVert = 0; break; }
                ix[i] = uint32_t(v);
                maxVert = std::max(maxVert, ix[i] + 1);
            }
            if (!maxVert) continue;
        }

        uint32_t instCount = 1;
        uint64_t instStride = 0;
        if (a->numInstances > 1 && !isMesh) {
            try {
                auto m1 = c->GetPostVSData(1, 0, stage);
                if (m1.vertexResourceId == m0.vertexResourceId && m1.vertexByteOffset > m0.vertexByteOffset) {
                    instStride = m1.vertexByteOffset - m0.vertexByteOffset;
                    instCount = std::min<uint32_t>(a->numInstances, 4096u);
                    if (m0.vertexByteSize != ~0ULL && m0.vertexByteSize > m0.vertexByteOffset) {
                        uint64_t avail = m0.vertexByteSize - m0.vertexByteOffset;
                        uint64_t perLast = uint64_t(maxVert - 1) * m0.vertexByteStride + 16;
                        if (avail < perLast) instCount = 0;
                        else {
                            uint64_t maxInst = 1 + (avail - perLast) / instStride;
                            instCount = uint32_t(std::min<uint64_t>(instCount, maxInst));
                        }
                    }
                }
            } catch (...) {
                instCount = 1;
            }
        }
        if (!instCount) continue;

        uint64_t singleInstSpan = uint64_t(maxVert - 1) * m0.vertexByteStride + 16;
        uint64_t totalVbBytes = uint64_t(instCount - 1) * instStride + singleInstSpan;
        if (totalVbBytes > (128ull << 20)) {
            if (instCount > 1 && instStride > 0 && singleInstSpan <= (128ull << 20)) {
                instCount = uint32_t(1 + ((128ull << 20) - singleInstSpan) / instStride);
                totalVbBytes = uint64_t(instCount - 1) * instStride + singleInstSpan;
            } else {
                continue;
            }
        }

        uint64_t drawTris = uint64_t(m0.numIndices / 3) * instCount;
        if (totalTris + drawTris > kMaxTotalTris) {
            uint64_t rem = (kMaxTotalTris - totalTris) / std::max<uint32_t>(1u, m0.numIndices / 3);
            if (!rem) break;
            instCount = uint32_t(std::min<uint64_t>(instCount, rem));
            totalVbBytes = uint64_t(instCount - 1) * instStride + singleInstSpan;
        }

        auto vb = c->GetBufferData(m0.vertexResourceId, m0.vertexByteOffset, totalVbBytes);
        if (vb.size() < singleInstSpan) continue;
        if (instCount > 1 && vb.size() < totalVbBytes) {
            instCount = uint32_t(1 + (vb.size() - singleInstSpan) / instStride);
        }

        rdc::d3d12_scene::ExtractedDraw ed;
        ed.eid = eid;
        ed.writesDepth = writesDepth;
        ed.isMesh = isMesh;
        ed.vpMinZ = vp.minDepth;
        ed.vpMaxZ = vp.maxDepth;
        ed.tris.reserve(size_t(instCount) * m0.numIndices);
        size_t sampleStep = std::max<size_t>(1, (size_t(instCount) * (m0.numIndices / 3)) / 48);
        size_t triCounter = 0;

        for (uint32_t inst = 0; inst < instCount; ++inst) {
            uint64_t baseOff = uint64_t(inst) * instStride;
            for (uint32_t j = 0; j < m0.numIndices; j += 3) {
                rdc::main_draw::Clip cl[3];
                bool finite = true;
                for (int k = 0; k < 3; ++k) {
                    uint64_t voff = baseOff + uint64_t(ix[j + k]) * m0.vertexByteStride;
                    if (voff + 16 > vb.size()) { finite = false; break; }
                    std::memcpy(&cl[k], vb.data() + voff, 16);
                    if (!std::isfinite(cl[k].x) || !std::isfinite(cl[k].y) ||
                        !std::isfinite(cl[k].z) || !std::isfinite(cl[k].w)) {
                        finite = false;
                        break;
                    }
                    if (!reverseZ) cl[k].z = cl[k].w - cl[k].z;
                }
                if (!finite) continue;
                ed.tris.insert(ed.tris.end(), cl, cl + 3);
                if ((triCounter++ % sampleStep) == 0 && ed.zSamples.size() < 64) {
                    for (int k = 0; k < 3; ++k) {
                        if (cl[k].w > 1e-3f) ed.zSamples.emplace_back(cl[k].w, cl[k].z);
                    }
                }
            }
        }
        if (ed.tris.empty()) continue;

        totalTris += ed.tris.size() / 3;
        e.remember(c, eid, false, isMesh);

        // Snapshot representative VS constant buffers for world-axes / projection decomposition.
        if (writesDepth && ed.tris.size() >= 150 && cbSnaps.size() < 16) {
            for (ShaderStage stg : {ShaderStage::Vertex, ShaderStage::Pixel}) {
                for (const auto &cb : ps.GetConstantBlocks(stg, true)) {
                    if (cbSnaps.size() >= 16) break;
                    uint64_t r = rid(cb.descriptor.resource);
                    if (!r || cb.descriptor.byteSize < 64) continue;
                    if (!seenCbKeys.emplace(r, cb.descriptor.byteOffset).second) continue;
                    uint64_t len = std::min<uint64_t>(cb.descriptor.byteSize, 4096);
                    auto data = c->GetBufferData(cb.descriptor.resource, cb.descriptor.byteOffset, len);
                    if (data.size() >= 64) {
                        cbSnaps.push_back({eid, std::vector<uint8_t>(data.begin(), data.end())});
                    }
                }
            }
        }

        draws.push_back(std::move(ed));
        ++processed;
        if ((processed % 128) == 0) {
            e.line("D3D12 PostVS extracted " + std::to_string(processed) + " draws, " +
                   std::to_string(totalTris) + " tris");
        }
    }

    e.line("D3D12 PostVS complete: " + std::to_string(draws.size()) + " draws, " +
           std::to_string(totalTris) + " tris");
    if (draws.empty()) return false;

    // 6. Calibrate primary camera depth coefficients (P22, P32) across draws.
    struct DepthCluster {
        double sumA = 0, sumB = 0, weight = 0;
        double avgA() const { return sumA / weight; }
        double avgB() const { return sumB / weight; }
    };
    std::vector<DepthCluster> clusters;
    auto accumulateClusters = [&](bool onlyDepthWriters) {
        for (const auto &d : draws) {
            if (onlyDepthWriters && !d.writesDepth) continue;
            double a = 0, b = 0, err = 0;
            if (!rdc::cam::fitDepthLine(d.zSamples, a, b, err)) continue;
            double w = double(d.tris.size() / 3);
            bool merged = false;
            for (auto &cl : clusters) {
                double ca = cl.avgA(), cb = cl.avgB();
                if (std::abs(a - ca) < 0.015 && std::abs(b - cb) <= std::max(0.02, 0.05 * std::max(b, cb))) {
                    cl.sumA += a * w;
                    cl.sumB += b * w;
                    cl.weight += w;
                    merged = true;
                    break;
                }
            }
            if (!merged) clusters.push_back({a * w, b * w, w});
        }
    };
    accumulateClusters(true);
    if (clusters.empty()) accumulateClusters(false);

    double fitP22 = 0.0, fitP32 = 0.1;
    if (!clusters.empty()) {
        auto bestCl = std::max_element(clusters.begin(), clusters.end(),
                                       [](const DepthCluster &x, const DepthCluster &y) { return x.weight < y.weight; });
        fitP22 = bestCl->avgA();
        fitP32 = bestCl->avgB();
    }

    const double aspect = double(view.w) / std::max(1u, view.h);
    float proj[6]{};
    float worldBasis[9]{};
    bool hasWorldBasis = false;
    std::string camSource = "depth-fit+default-fov";

    for (const auto &snap : cbSnaps) {
        if (rdc::cam::decomposeProjectionFromCBuffer(snap.data.data(), snap.data.size(),
                                                   aspect, fitP22, fitP32, !reverseZ,
                                                   proj, worldBasis, hasWorldBasis)) {
            camSource = std::string(hasWorldBasis ? "cbuffer-viewproj" : "cbuffer-proj") +
                        "@EID" + std::to_string(snap.eid);
            break;
        }
    }
    if (camSource == "depth-fit+default-fov") {
        rdc::cam::fallbackProjection(aspect, fitP22, fitP32, proj);
    }

    Export::write(os::join(e.out, "camera.bin"), std::vector<uint8_t>((uint8_t *)proj, (uint8_t *)proj + sizeof(proj)));
    if (hasWorldBasis) {
        Export::write(os::join(e.out, "world-axes.bin"),
                      std::vector<uint8_t>((uint8_t *)worldBasis, (uint8_t *)worldBasis + sizeof(worldBasis)));
    }
    e.line("D3D12 camera (" + camSource + "): P00=" + std::to_string(proj[0]) +
           " P11=" + std::to_string(proj[1]) + " P20=" + std::to_string(proj[2]) +
           " P21=" + std::to_string(proj[3]) + " P22=" + std::to_string(proj[4]) +
           " P32=" + std::to_string(proj[5]) + " worldAxes=" + (hasWorldBasis ? "yes" : "no"));

    // 7. Per-pixel Z-buffer witness across all extracted draws (Tier 1: writesDepth, Tier 2: DepthEqual fill).
    const size_t pixelCount = size_t(view.w) * view.h;
    std::vector<rdc::main_draw::Hit> hits(pixelCount);
    for (size_t i = 0; i < pixelCount; ++i) hits[i].depth = finalDepth[i];

    std::vector<uint32_t> triPerDraw(draws.size(), 0);
    std::vector<std::vector<rdc::main_draw::Point>> drawCameraTris(draws.size());
    std::vector<bool> drawIsPrimaryProj(draws.size(), false);
    uint64_t rasterBudget = 2500000000ull;

    auto unprojectDraw = [&](size_t di) {
        auto &out = drawCameraTris[di];
        if (!out.empty()) return;
        const auto &d = draws[di];
        out.reserve(d.tris.size());
        size_t checked = 0, matched = 0;
        rdc::main_draw::Point tmp{};
        for (size_t k = 0; k < d.tris.size() && checked < 64; k += 3) {
            const auto &c0 = d.tris[k];
            if (c0.w > 1e-3f) {
                ++checked;
                if (rdc::main_draw::cameraVertex(c0, proj, tmp)) ++matched;
            }
        }
        bool primary = (checked == 0) || (matched * 10 >= checked * 9);
        drawIsPrimaryProj[di] = primary;
        if (!primary) return; // Non-primary draws are filtered & rasterized in lockstep inside runTier.

        for (size_t k = 0; k < d.tris.size(); k += 3) {
            rdc::main_draw::Point tri[3];
            bool ok = true;
            for (int v = 0; v < 3; ++v) {
                const auto &cl = d.tris[k + v];
                if (cl.w <= 1e-5f || !rdc::main_draw::cameraVertex(cl, proj, tri[v])) { ok = false; break; }
            }
            if (!ok) continue;
            const auto &a0 = tri[0], &b0 = tri[1], &d0 = tri[2];
            double ux = b0.x - a0.x, uy = b0.y - a0.y, uz = b0.z - a0.z;
            double vx = d0.x - a0.x, vy = d0.y - a0.y, vz = d0.z - a0.z;
            if (uy * vz == uz * vy && uz * vx == ux * vz && ux * vy == uy * vx) continue;
            out.push_back(a0);
            out.push_back(b0);
            out.push_back(d0);
        }
    };

    auto runTier = [&](bool wantWritesDepth) {
        for (size_t di = 0; di < draws.size(); ++di) {
            const auto &d = draws[di];
            if (d.writesDepth != wantWritesDepth) continue;
            if (!rasterBudget) break;

            const float vpSpan = d.vpMaxZ - d.vpMinZ;
            const float vpBase = reverseZ ? d.vpMinZ : (1.0f - d.vpMaxZ);
            bool anyMatch = false;

            for (size_t k = 0; k < d.tris.size() && !anyMatch; k += 3) {
                if (!rasterBudget) break;
                rdc::main_draw::rasterWitness(&d.tris[k], int(view.w), int(view.h), rasterBudget, [&](size_t idx, float zNdc) {
                    if (anyMatch || (!wantWritesDepth && hits[idx].tri != 0)) return;
                    float zBuf = vpBase + zNdc * vpSpan;
                    float fd = finalDepth[idx];
                    if (fd <= 1e-6f) return;
                    if (std::abs(zBuf - fd) <= std::max(3e-5f, fd * 8e-4f)) anyMatch = true;
                });
            }

            if (!anyMatch) continue;
            unprojectDraw(di);

            std::vector<uint32_t> witnessTri(pixelCount, 0);
            std::vector<float> witnessDelta(pixelCount, 1.f);
            std::vector<float> witnessProjZ(pixelCount, 0.f);
            std::vector<size_t> touched;

            if (drawIsPrimaryProj[di]) {
                const auto &camTris = drawCameraTris[di];
                if (camTris.empty()) continue;
                for (size_t t = 0; t < camTris.size(); t += 3) {
                    if (!rasterBudget) break;
                    rdc::main_draw::Clip clip[3];
                    for (int v = 0; v < 3; ++v) {
                        const auto &pt = camTris[t + v];
                        clip[v] = {proj[0] * pt.x + proj[2] * pt.z,
                                   proj[1] * pt.y + proj[3] * pt.z,
                                   proj[4] * pt.z + proj[5],
                                   pt.z};
                    }
                    const uint32_t outTriId = uint32_t(t / 3) + 1;
                    rdc::main_draw::rasterWitness(clip, int(view.w), int(view.h), rasterBudget, [&](size_t idx, float zNdc) {
                        if (!wantWritesDepth && hits[idx].tri != 0) return;
                        float zBuf = vpBase + zNdc * vpSpan;
                        float fd = finalDepth[idx];
                        if (fd <= 1e-6f) return;
                        float delta = std::abs(zBuf - fd);
                        if (delta <= std::max(3e-5f, fd * 8e-4f) && delta < witnessDelta[idx]) {
                            if (!witnessTri[idx]) touched.push_back(idx);
                            witnessDelta[idx] = delta;
                            witnessTri[idx] = outTriId;
                            witnessProjZ[idx] = fd;
                        }
                    });
                }
            } else {
                std::vector<rdc::main_draw::Point> filtered;
                filtered.reserve(d.tris.size());
                uint32_t nextTriId = 0;
                for (size_t k = 0; k < d.tris.size(); k += 3) {
                    if (!rasterBudget) break;
                    rdc::main_draw::Point tri[3];
                    bool ok = true;
                    for (int v = 0; v < 3; ++v) {
                        const auto &cl = d.tris[k + v];
                        if (cl.w <= 1e-5f) { ok = false; break; }
                        float ndcX = cl.x / cl.w, ndcY = cl.y / cl.w, z = cl.w;
                        tri[v] = {(ndcX - proj[2]) / proj[0] * z, (ndcY - proj[3]) / proj[1] * z, z};
                        if (!std::isfinite(tri[v].x) || !std::isfinite(tri[v].y) || !std::isfinite(tri[v].z)) {
                            ok = false; break;
                        }
                    }
                    if (!ok) continue;
                    const auto &a0 = tri[0], &b0 = tri[1], &d0 = tri[2];
                    double ux = b0.x - a0.x, uy = b0.y - a0.y, uz = b0.z - a0.z;
                    double vx = d0.x - a0.x, vy = d0.y - a0.y, vz = d0.z - a0.z;
                    if (uy * vz == uz * vy && uz * vx == ux * vz && ux * vy == uy * vx) continue;
                    filtered.push_back(a0);
                    filtered.push_back(b0);
                    filtered.push_back(d0);
                    ++nextTriId;
                    rdc::main_draw::rasterWitness(&d.tris[k], int(view.w), int(view.h), rasterBudget, [&](size_t idx, float zNdc) {
                        if (!wantWritesDepth && hits[idx].tri != 0) return;
                        float zBuf = vpBase + zNdc * vpSpan;
                        float fd = finalDepth[idx];
                        if (fd <= 1e-6f) return;
                        float delta = std::abs(zBuf - fd);
                        if (delta <= std::max(3e-5f, fd * 8e-4f) && delta < witnessDelta[idx]) {
                            if (!witnessTri[idx]) touched.push_back(idx);
                            witnessDelta[idx] = delta;
                            witnessTri[idx] = nextTriId;
                            float avgW = (a0.z + b0.z + d0.z) / 3.f;
                            witnessProjZ[idx] = std::max(fd, proj[4] + proj[5] / std::max(1e-4f, avgW));
                        }
                    });
                }
                drawCameraTris[di] = std::move(filtered);
            }

            if (touched.empty()) continue;
            triPerDraw[di] = uint32_t(touched.size());
            for (size_t idx : touched) {
                hits[idx].eid = d.eid;
                hits[idx].tri = witnessTri[idx];
                hits[idx].depth = witnessProjZ[idx];
            }
        }
    };

    runTier(true);
    runTier(false);

    // 8. Export main_<eid>.tri, main_hits.bin, d3d12_depth.bin, and visibility_events.bin.
    auto list = Json::arr();
    size_t matchedPixels = 0;
    std::unordered_map<uint32_t, uint32_t> finalCounts;
    for (const auto &h : hits) {
        if (h.tri) {
            ++matchedPixels;
            ++finalCounts[h.eid];
        }
    }
    uint32_t parts = 0;
    for (size_t di = 0; di < draws.size(); ++di) {
        const auto &d = draws[di];
        uint32_t pixCnt = finalCounts[d.eid];
        if (!pixCnt || drawCameraTris[di].empty()) continue;
        const auto &tris = drawCameraTris[di];
        os::write_file(os::join(e.out, "main_" + std::to_string(d.eid) + ".tri"),
                       tris.data(), tris.size() * sizeof(rdc::main_draw::Point));
        auto entry = Json::obj();
        jset(entry, "eid", Json::num(d.eid));
        jset(entry, "triangles", Json::num(double(tris.size() / 3)));
        jset(entry, "pixels", Json::num(pixCnt));
        jpush(list, std::move(entry));
        ++parts;
    }

    if (!parts) {
        e.line("D3D12 depth scene: 0 draws witnessed final depth pixels");
        return false;
    }

    os::write_file(os::join(e.out, "main_hits.bin"), hits.data(), hits.size() * sizeof(rdc::main_draw::Hit));
    os::write_file(os::join(e.out, "d3d12_depth.bin"), finalDepth.data(), finalDepth.size() * sizeof(float));

    std::vector<uint32_t> eventOwners(pixelCount, 0);
    for (size_t i = 0; i < pixelCount; ++i) eventOwners[i] = hits[i].tri ? hits[i].eid : 0u;
    os::write_file(os::join(e.out, "visibility_events.bin"), eventOwners.data(), eventOwners.size() * 4);

    auto rect = Json::obj();
    jset(rect, "sourceWidth", Json::num(dsv.width));
    jset(rect, "sourceHeight", Json::num(dsv.height));
    jset(rect, "x", Json::num(view.x));
    jset(rect, "y", Json::num(view.y));
    jset(rect, "width", Json::num(view.w));
    jset(rect, "height", Json::num(view.h));
    jset(e.meta.root, "visibilityView", std::move(rect));

    auto evidence = Json::obj();
    jset(evidence, "status", Json::str("d3d12-main-depth+postvs-calibrated"));
    jset(evidence, "depthFormat", Json::str(fmt_name(dsv)));
    jset(evidence, "msaaSamples", Json::num(dsv.msSamp));
    jset(evidence, "reverseZ", Json::boolean_(reverseZ));
    jset(evidence, "cameraSource", Json::str(camSource));
    jset(evidence, "drawsExported", Json::num(parts));
    jset(evidence, "witnessedPixels", Json::num(double(matchedPixels)));
    jset(e.meta.root, "layoutEvidence", std::move(evidence));

    jset(e.meta.root, "profile", Json::str("d3d12-depth-v1"));
    auto g = Json::arr();
    jpush(g, Json::num(view.w));
    jpush(g, Json::num(view.h));
    jset(e.meta.root, "geometry", std::move(g));
    jset(e.meta.root, "depthEvent", Json::num(depthEvent));
    jset(e.meta.root, "mainDepthEvent", Json::num(depthEvent));
    jset(e.meta.root, "visibilityResource", Json::num((double)rid(dsv.resourceId)));
    jset(e.meta.root, "mainCameraDraws", std::move(list));
    jset(e.meta.root, "mainDepthForeground", Json::num(double(fgPixels)));
    jset(e.meta.root, "mainDepthMatched", Json::num(double(matchedPixels)));
    jset(e.meta.root, "mainDrawLimitHit", Json::boolean_(!rasterBudget || totalTris >= kMaxTotalTris));
    jset(e.meta.root, "visibilityEventPixels", Json::num(double(matchedPixels)));
    jset(e.meta.root, "visibilityEventsTested", Json::num(double(draws.size())));
    jset(e.meta.root, "visibilityEventLimitHit", Json::boolean_(!rasterBudget || totalTris >= kMaxTotalTris));
    e.record();

    e.line("D3D12 depth scene exported " + std::to_string(parts) + " draws; witnessed " +
           std::to_string(matchedPixels) + "/" + std::to_string(fgPixels) + " foreground pixels");
    return true;
}
