#pragma once
#include "capture_layout.hpp"
#include "os.hpp"
#include <cstring>
#include <map>
#include <set>
namespace rdc {
inline std::vector<uint32_t> u32File(const std::string &p) {
    auto b = os::read_file(p);
    if (b.size() % 4) throw std::runtime_error("misaligned u32 file " + p);
    std::vector<uint32_t> v(b.size() / 4);
    if (!b.empty()) memcpy(v.data(), b.data(), b.size());
    return v;
}
inline const CaptureLayout &requiredLayout(const std::string &profile) {
    if (const auto *p=layoutFor(profile)) return *p;
    throw std::runtime_error("unrecognised visibility layout: "+profile);
}
struct Sample { uint32_t key, inst; float z; };
static_assert(sizeof(Sample) == 12);
struct Decoded {
    uint32_t w, h;
    std::vector<std::array<uint32_t, 4>> rows;   // instance, primitive, mesh, hierarchy
    std::vector<Sample> px;                      // w*h
    uint32_t resources = 0, visibleKeys = 0;
};
static_assert(sizeof(std::array<uint32_t, 4>) == 16);
inline Decoded decode(const std::string &d, uint32_t w, uint32_t h, const CaptureLayout &layout) {
    if (!w || !h || uint64_t(w) * h > 20'000'000) throw std::runtime_error("visibility dimensions out of range");
    auto raw = u32File(os::join(d, "t12.bin"));
    if (raw.size() != uint64_t(w) * h * 2) throw std::runtime_error("short visibility buffer");
    auto cl = u32File(os::join(d, "t" + std::to_string(layout.clusterSlot) + ".bin"));
    auto t0 = u32File(os::join(d, "t0.bin"));
    auto t2 = u32File(os::join(d, "t2.bin"));
    auto b2 = u32File(os::join(d, "b2.bin"));
    if (b2.size() < 3) throw std::runtime_error("short GPUScene layout");
    uint32_t shift = b2[0], mask = b2[1], stride = b2[2];
    if (!(shift > 0 && shift < 32 && mask == (1u << shift) - 1 && stride)) throw std::runtime_error("unknown GPUScene tile layout");
    std::map<uint32_t,std::array<uint32_t,4>> owners;
    // UE packs two words of owner bits into either an 8- or a 12-byte record.
    // Validate every referenced slot, GPUScene row and mesh/hierarchy pair.
    Decoded out; out.w = w; out.h = h; out.px.resize(size_t(w) * h);
    std::vector<std::array<uint32_t, 4>> rows;
    std::vector<uint32_t> keys;
    rows.reserve(4096); keys.reserve(size_t(w) * h / 8);
    for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
        size_t i = size_t(y) * w + x;
        uint32_t key = raw[i * 2], z = raw[i * 2 + 1];
        out.px[i] = {key, 0xffffffffu, 0};
        memcpy(&out.px[i].z, &z, 4);
        if (!(key >> 7)) continue;
        keys.push_back(key);
        size_t ci = (key >> 7) - 1;
        const size_t base = ci * layout.clusterWords;
        if (base + layout.clusterWords > cl.size()) throw std::runtime_error("visible cluster outside bound buffer");
        uint32_t inst = (cl[base] >> 17) | ((cl[base + 1] & 511u) << 15);
        out.px[i].inst = inst;
        if (owners.contains(inst)) continue;
        const uint64_t io = (uint64_t(inst >> shift) * stride + (inst & mask))*4;
        if (io >= t0.size()) throw std::runtime_error("instance outside GPUScene");
        uint32_t prim = t0[size_t(io)] & 0xfffffu;
        const size_t po = size_t(prim) * layout.primitiveFloat4s * 4;
        if (po + layout.primitiveFloat4s*4 > t2.size()) throw std::runtime_error("primitive outside GPUScene");
        uint32_t mesh = t2[po + 24*4+3], hier = t2[po + 25*4+3];
        if (mesh==UINT32_MAX || hier==UINT32_MAX) throw std::runtime_error("invalid mesh/hierarchy");
        owners[inst] = {inst,prim,mesh,hier};
    }
    for (auto &[id,row]:owners) rows.push_back(row);
    auto uniq = [](auto &v) { std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end()); };
    if (rows.empty()) throw std::runtime_error("visibility contains no instance");
    uniq(keys);
    std::set<uint32_t> insts, resources, hiers;
    std::set<std::pair<uint32_t, uint32_t>> pairs;
    for (auto &r : rows) { insts.insert(r[0]); resources.insert(r[2]); hiers.insert(r[3]); pairs.insert({r[2], r[3]}); }
    if (insts.size() != rows.size()) throw std::runtime_error("inconsistent instance mapping");
    if (pairs.size() != resources.size() || hiers.size() != resources.size()) throw std::runtime_error("ambiguous runtime mesh/hierarchy mapping");
    out.rows = std::move(rows);
    out.resources = (uint32_t)resources.size();
    out.visibleKeys = (uint32_t)keys.size();
    return out;
}

} // namespace rdc
