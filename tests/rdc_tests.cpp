// Synthetic tests for the C++20 module ABI. No game files or captures needed.
#include "json.hpp"
#include "os.hpp"
#include "rdc_abi.h"
#include "draw_ids.hpp"
#include "capture_view.hpp"
#include "main_draw.hpp"
#include "event_provenance.hpp"
#include "camera_solve.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace rdc;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static std::string module_dir() { return os::exe_dir(); }
static rdc_fn load(const std::string &dll, const char *sym) {
    auto p = os::join(module_dir(), dll + ".dll");
    HMODULE h = LoadLibraryW(os::path(p).c_str());
    if (!h) { printf("cannot load %s\n", dll.c_str()); return nullptr; }
    return (rdc_fn)GetProcAddress(h, sym);
}
static Json call(rdc_fn fn, const Json::Value &v) { return Json::parse(fn((Json{.root = v}).dump().c_str())); }
static Json::Value obj(std::initializer_list<std::pair<std::string, Json::Value>> kv) {
    Json::Value v = Json::obj(); for (auto &[k, x] : kv) jset(v, k, x); return v;
}
static std::string tempfile(const std::string &name) { return os::join(os::env("TEMP"), name); }

int main() {
    {
        using namespace rdc::event;using M=Match;
        CHECK(witness(0,M::no,M::yes,11)==11 && witness(11,M::yes,M::yes,12)==11);
        CHECK(witness(0,M::yes,M::yes,12)==0 && witness(11,M::yes,M::no,12)==0);
        CHECK(witness(11,M::uncertain,M::yes,12)==0 && witness(11,M::no,M::uncertain,12)==0);
        CHECK(sameLocalDepth({128+96,13},{8192+96,13}));
        CHECK(!sameLocalDepth({128+96,13},{8192+97,13})&&!sameLocalDepth({128+96,13},{8192+96,14}));
        uint32_t a[]={123,456,789},b[]={123,456,987};
        CHECK(sameCluster(a,b,2)&&!sameCluster(a,b,3));
    }
    {
        using namespace rdc::main_draw;
        float p[]={2,3,.1f,-.2f,0,10};Point v{};
        CHECK(cameraVertex({24,22,10,40},p,v)&&v.x==10&&v.y==10&&v.z==40);
        CHECK(!cameraVertex({24,22,9,40},p,v)); // different projection
        CHECK(foreground(.03047338f,.00361495f)&&!foreground(.02f,.02f)&&!foreground(.01f,.02f));
        Clip triangle[]={{-1,-1,.5f,1},{1,-1,.5f,1},{0,1,.5f,1}};
        uint64_t budget=100;int n=0;rasterWitness(triangle,4,4,budget,[&](size_t i,float z){CHECK(i<16&&z==.5f);++n;});
        CHECK(n==8&&budget<100);
        budget=1;n=0;rasterWitness(triangle,4,4,budget,[&](size_t,float){++n;});CHECK(n==0&&budget==0);
    }
    // A depth pass can render into a small or offset rectangle of a larger allocation.
    {
        auto pbz=depthView(1728,972,0,0,960,540,true,0,0,960,540,2048,1152);
        CHECK(pbz.w==960 && pbz.h==540);
        CHECK(depthView(1920,1080,0,0,1920,1080,true,0,0,1920,1080,2048,1152).full(1920,1080));
        auto rect=depthView(8,4,2,1,4,2,true,2,1,4,2,1200,600);
        CHECK(rect.x==2 && rect.y==1 && rect.w==4 && rect.h==2);
        CHECK(depthView(8,4,0,0,8,4,true,2,1,4,2,1200,600).full(8,4)); // scissor alone is not a view
        CHECK(depthView(8,4,2,1,4,2,true,2,1,1,2,1200,600).full(8,4)); // partial scissor
        CHECK(depthView(1728,972,0,0,960,540,false,0,0,0,0,1200,900).full(1728,972)); // different presentation aspect
        CHECK(depthView(8,4,6,3,4,2,false,0,0,0,0,1200,600).full(8,4)); // invalid bounds
        CHECK(depthView(8,4,.25,0,4,2,false,0,0,0,0,1200,600).full(8,4)); // fractional
        std::vector<uint8_t> bytes(8*4*8);
        auto set=[&](int x,int y,uint32_t key,uint32_t z){auto* p=bytes.data()+(y*8+x)*8;
            memcpy(p,&key,4);memcpy(p+4,&z,4);};
        for(uint32_t y=0;y<2;++y)for(uint32_t x=0;x<4;++x)set(x+2,y+1,(x+y*4+1)<<7,0x3f000000u+x+y*4);
        CHECK(!otherVisiblePixels(bytes,8,4,rect));auto cropped=cropVisibility(bytes,8,4,rect);
        CHECK(cropped.size()==4*2*8);
        for(int y=0;y<2;++y) CHECK(!memcmp(cropped.data()+y*32,bytes.data()+((y+1)*8+2)*8,32));
        set(0,3,128,0);CHECK(otherVisiblePixels(bytes,8,4,rect)); // preserve another view
        // Clip -> full raster pixel -> crop-local NDC, then picking/unprojection,
        // must agree even when the HW draw used the full-size viewport.
        float xclip=0,yclip=0,wclip=2;
        auto localX=(xclip/wclip+1)*4 + rect.localX(0),localY=(1-yclip/wclip)*2 + rect.localY(0);
        CHECK(localX==2 && localY==1);
        CHECK(2*localX/rect.w-1==0 && 1-2*localY/rect.h==0);
    }
    // Event colours are frame-local provenance, not owner/asset IDs or file order.
    {
        CHECK(batchEvent("hw_42","hw_")==42);CHECK(batchEvent("gmesh_57","gmesh_")==57);
        for(auto bad:{"gmesh_42","hw_","hw_12z","hw_-2","hw_4294967296","hw_4294967295"})
            CHECK(batchEvent(bad,"hw_")==0);
        DrawOwners d;d.observe(128,51,17);d.observe(129,51,18);d.observe(256,52,17);
        CHECK(d.lookup(128,51)==17 && d.lookup(129,51)==18 && d.lookup(256,52)==17);
        d.observe(128,51,17);CHECK(d.lookup(128,51)==17);CHECK(d.lookup(128,52)==0);
        d.observe(128,51,42);d.observe(128,51,17);CHECK(d.lookup(128,51)==0);
        d.observe(129,52,18);CHECK(d.lookup(129,51)==0 && d.lookup(129,52)==0);
        d.observe(0,51,17);d.observe(512,UINT32_MAX,17);CHECK(!d.lookup(0,51) && !d.lookup(512,UINT32_MAX));
        d.clear();CHECK(d.lookup(256,52)==0);
    }
    // ---- JSON reader/writer ----
    {
        auto j = Json::parse(R"({"a":[1,2,{"b":"hi\n"}],"c":true,"d":null})");
        CHECK(j.root.number("c") == 0);
        CHECK(j.root.array("a").size() == 3);
        CHECK(j.root.array("a")[2].find("b")->str == "hi\n");
        CHECK(Json::parse(j.dump()).root.array("a")[0].num == 1);
    }
    // ---- common: sha256, uuid, file IO ----
    auto common = load("common", "rdc_common");
    if (!common) return 1;
    {
        auto p = tempfile("rdc-test-common.bin");
        std::vector<uint8_t> b{0, 1, 2, 3, 254, 255};
        os::write_file(p, b.data(), b.size());
        auto r = call(common, obj({{"op", Json::str("sha256")}, {"path", Json::str(p)}}));
        CHECK(r.root.string("value") == "7ea646958715ed687aa9ac2f5d785feb1a93411f4f25fdd6c7fcc6ab07fdf0e3");
        CHECK(r.root.string("value").size() == 64);
        auto sz = call(common, obj({{"op", Json::str("fileSize")}, {"path", Json::str(p)}}));
        CHECK(sz.root.number("value") == 6);
        auto u = call(common, obj({{"op", Json::str("uuid")}}));
        CHECK(u.root.string("value").size() == 32);
        for (char c : u.root.string("value")) CHECK(isalnum((unsigned char)c));
        os::remove_file(p);
    }
    // ---- assets: canonicalFile ----
    auto assets = load("assets", "rdc_assets");
    if (!assets) return 1;
    {
        auto r = call(assets, obj({{"op", Json::str("canonicalFile")}, {"path", Json::str("/Game/Content/Maps/Foo.uasset")}}));
        CHECK(r.root.string("value") == "/Game/Maps/Foo");
        r = call(assets, obj({{"op", Json::str("canonicalFile")}, {"path", Json::str("C:/pkg/Engine/Content/Bar/Thing.uasset")}}));
        CHECK(r.root.string("value") == "/Engine/Bar/Thing");
        r = call(assets, obj({{"op", Json::str("canonicalFile")}, {"path", Json::str("x/Plugins/P/Content/A.umap")}}));
        CHECK(r.root.string("value").empty());
        r = call(assets, obj({{"op", Json::str("canonicalFile")}, {"path", Json::str("no.txt")}}));
        CHECK(r.root.string("value").empty());
    }
    {
        // resolve: hints only apply to visible mesh ids and indexed package paths
        auto r = call(assets, obj({{"op", Json::str("resolve")}, {"location", Json::str("")},
            {"capture", Json::str("c.rdc")}, {"digest", Json::str("abc")},
            {"ids", [] { auto a = Json::arr(); jpush(a, Json::num(7)); return a; }()},
            {"markers", Json::obj()}}));
        CHECK(r.root.boolean("ok"));
        CHECK(r.root.has("matches"));
    }
    // ---- importer: decode rejects bad geometry, patchesReady is defensive ----
    auto importer = load("importer", "rdc_import");
    if (!importer) return 1;
    // Exercise slot 2 (not slot 1, where the two record strides look identical).
    for(bool pbz:{false,true}){
        auto d=tempfile("rdc-layout-"+os::uuid()); os::make_dirs(d);
        auto put=[&](const std::string &name,const std::vector<uint32_t>& a){
            os::write_file(os::join(d,name),a.data(),a.size()*sizeof(a[0]));};
        auto run=[&](){auto dims=Json::arr();jpush(dims,Json::num(1));jpush(dims,Json::num(1));
            return call(importer,obj({{"op",Json::str("decode")},{"dir",Json::str(d)},{"dims",std::move(dims)},
                {"profile",Json::str(pbz?"pbz-nanite-v1":"gow-nanite-v1")}}));};
        unsigned cw=pbz?3:2,stride=pbz?44:45;
        put("t12.bin",{256,0});put("b2.bin",{1,1,2});
        std::vector<uint32_t> cl(cw*2);cl[cw]=1u<<17; put(pbz?"t9.bin":"t10.bin",cl);
        std::vector<uint32_t> t0(8); t0[4]=1;put("t0.bin",t0);
        std::vector<uint32_t> t2(stride*8);t2[(stride+24)*4+3]=700;t2[(stride+25)*4+3]=13; put("t2.bin",t2);
        auto r=run(); CHECK(r.root.boolean("ok"));
        if(r.root.boolean("ok")){const auto &a=r.root.array("rowValues").at(0).arr;
            CHECK(a[0].num==1 && a[1].num==1 && a[2].num==700 && a[3].num==13);}
        put("t12.bin",{384,0});CHECK(!run().root.boolean("ok"));
        os::fs::remove_all(os::path(d));
    }
    {
        const std::string id=os::uuid(), capture=tempfile("rdc-cache-"+id+".rdc");
        os::write_text(capture,id); // Unique digest; never touch another test or user's cache.
        auto prepare=[&](){return call(importer,obj({{"op",Json::str("prepare")},{"capture",Json::str(capture)}}));};
        auto first=prepare(); CHECK(first.root.boolean("ok") && !first.root.boolean("cached"));
        auto version=first.root.string("cacheVersion"), digest=first.root.string("digest"), out=first.root.string("out");
        CHECK(!version.empty() && digest==os::sha256_file(capture));
        if(!out.empty() && digest==os::sha256_file(capture)){
            auto base=os::dirname(out);CHECK(os::filename(os::dirname(base))==digest);
            os::make_dirs(out);os::write_text(os::join(out,"image.rgbpack"),"x");os::write_text(os::join(out,"geometry.gmap"),"x");
            os::write_text(os::join(base,"active"),os::filename(out));
            Json doc;jset(doc.root,"captureSha256",Json::str(digest));auto manifest=os::join(out,"manifest.json");
            os::write_text(manifest,doc.dump());CHECK(!prepare().root.boolean("cached"));
            jset(doc.root,"cacheVersion",Json::str("old"));os::write_text(manifest,doc.dump());CHECK(!prepare().root.boolean("cached"));
            jset(doc.root,"cacheVersion",Json::str(version));os::write_text(manifest,doc.dump());CHECK(prepare().root.boolean("cached"));
            os::remove_file(os::join(base,"active"));os::remove_file(manifest);
            os::remove_file(os::join(out,"image.rgbpack"));os::remove_file(os::join(out,"geometry.gmap"));
            os::fs::remove(os::path(out));os::fs::remove(os::path(base));os::fs::remove(os::path(os::dirname(base)));
        }
        os::remove_file(capture);
    }
    {
        auto r = call(importer, obj({{"op", Json::str("decode")}, {"dir", Json::str(tempfile("rdc-nonexistent"))},
            {"dims", [] { auto a = Json::arr(); jpush(a, Json::num(2)); jpush(a, Json::num(2)); return a; }()}}));
        CHECK(!r.root.boolean("ok"));
        CHECK(!r.root.string("error").empty());
        r = call(importer, obj({{"op", Json::str("patchesReady")}, {"dir", Json::str(tempfile("rdc-nonexistent"))}}));
        CHECK(!r.root.boolean("ok"));  // missing manifest is an error, not a silent false
    }
    // ---- importer: visibilityPatches on a synthetic 4x3 gmap ----
    {
        std::string d = tempfile("rdc-test-patches");
        os::make_dirs(d);
        uint32_t w = 4, h = 3;
        float proj[6] = {1, 1, 0, 0, 0, 1};
        os::write_file(os::join(d, "camera.bin"), proj, 24);
        std::vector<uint8_t> gmap;
        auto put32 = [&](uint32_t x) { gmap.insert(gmap.end(), (uint8_t *)&x, (uint8_t *)&x + 4); };
        put32(0x32504d47); put32(1); put32(w); put32(h); put32(0); put32(0); put32(0);
        for (uint32_t i = 0; i < w * h; ++i) {
            float z = .25f;
            put32((3u << 7) | 5u); put32(7); gmap.insert(gmap.end(), (uint8_t *)&z, (uint8_t *)&z + 4);
        }
        os::write_file(os::join(d, "geometry.gmap"), gmap.data(), gmap.size());
        auto r = call(importer, obj({{"op", Json::str("visibilityPatches")}, {"dir", Json::str(d)},
            {"out", Json::str(d)}, {"width", Json::num(w)}, {"height", Json::num(h)}}));
        CHECK(r.root.boolean("ok"));
        CHECK(r.root.number("triangles") == 12);  // 3 rows x 2 valid blocks x 2 tris
        CHECK(r.root.number("adjacency") == 1);
        CHECK(os::is_file(os::join(d, "vis_patches.bin")));
        CHECK(os::is_file(os::join(d, "vis_patches.own")));
        CHECK(os::is_file(os::join(d, "vis_patches.mask")));
        // A distant surface at the same depth is NOT a neighbour: mixing its
        // pixels into the flat plane must not create long connecting triangles.
        std::vector<uint8_t> gmapFar = gmap;
        for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
            uint32_t i = y * w + x;
            if (x == 1 || x == 2) { float z = .5f; memcpy(gmapFar.data() + 28 + 12 * i + 8, &z, 4); }
        }
        os::write_file(os::join(d, "geometry.gmap"), gmapFar.data(), gmapFar.size());
        auto r2 = call(importer, obj({{"op", Json::str("visibilityPatches")}, {"dir", Json::str(d)},
            {"out", Json::str(d)}, {"width", Json::num(w)}, {"height", Json::num(h)}}));
        CHECK(r2.root.boolean("ok"));
        CHECK(r2.root.number("triangles") < 12);  // distant blocks no longer joined
        // Every emitted edge stays within the local pixel footprint.
        auto b = os::read_file(os::join(d, "vis_patches.bin"));
        uint32_t n; memcpy(&n, b.data() + 8, 4);
        double maxEdge = 0;
        for (uint32_t k = 0; k + 2 < n; k += 3) for (int j = 0; j < 3; ++j) {
            float p[3], q[3];
            memcpy(p, b.data() + 16 + 12 * (k + j), 12);
            memcpy(q, b.data() + 16 + 12 * (k + (j + 1) % 3), 12);
            double dx = p[0] - q[0], dy = p[1] - q[1], dz = p[2] - q[2];
            maxEdge = std::max(maxEdge, sqrt(dx * dx + dy * dy + dz * dz));
        }
        CHECK(maxEdge < 3.0);
        for (auto n : {"camera.bin", "geometry.gmap", "vis_patches.bin", "vis_patches.own", "vis_patches.mask"}) os::remove_file(os::join(d, n));
        // Old caches (no adjacency marker) must be reported as stale.
        Json stale; jset(stale.root, "profile", Json::str("gow-nanite-v1"));
        jset(stale.root, "width", Json::num(w)); jset(stale.root, "height", Json::num(h));
        jset(stale.root, "visibilityPatch", [] { auto o = Json::obj(); jset(o, "triangles", Json::num(12)); jset(o, "vertices", Json::num(36)); return o; }());
        os::write_text(os::join(d, "manifest.json"), stale.dump(2));
        auto rr = call(importer, obj({{"op", Json::str("patchesReady")}, {"dir", Json::str(d)}}));
        CHECK(rr.root.boolean("ok"));
        CHECK(!rr.root.boolean("value"));
        os::remove_file(os::join(d, "manifest.json"));
        os::fs::remove_all(os::path(d));
    }
    // ---- importer: context writes the viewer's session files ----
    {
        std::string d = tempfile("rdc-test-context");
        os::make_dirs(d);
        Json m; jset(m.root, "profile", Json::str("gow-nanite-v1"));
        jset(m.root, "meshIds", [] { auto a = Json::arr(); jpush(a, Json::num(7)); return a; }());
        jset(m.root, "primary", Json::str("Captured image"));
        jset(m.root, "warnings", Json::arr());
        os::write_text(os::join(d, "manifest.json"), m.dump(2));
        auto matches = Json::obj(); jset(matches, "7", Json::str("/Game/Foo"));
        auto stats = Json::obj(); jset(stats, "mapped", Json::num(1)); jset(stats, "visibleMeshes", Json::num(1));
        auto r = call(importer, obj({{"op", Json::str("context")}, {"dir", Json::str(d)}, {"capture", Json::str("c.rdc")},
            {"matches", std::move(matches)}, {"stats", std::move(stats)}, {"warnings", Json::arr()}}));
        CHECK(r.root.boolean("ok"));
        std::string s = r.root.string("session");
        CHECK(os::is_file(os::join(s, "names.tsv")));
        CHECK(os::is_file(os::join(s, "visible-meshes.tsv")));
        CHECK(os::is_file(os::join(s, "session.json")));
        CHECK(os::is_file(os::join(s, "panel.txt")));
        CHECK(os::read_text(os::join(s, "names.tsv")) == "7\t/Game/Foo\n");
        for (auto n : {"names.tsv", "visible-meshes.tsv", "session.json", "panel.txt", "manifest.json"}) os::remove_file(os::join(s, n));
        os::fs::remove_all(os::path(d));
    }
    // ---- link: missing dataset is a clean error ----
    auto link = load("link", "rdc_link");
    if (!link) return 1;
    {
        auto r = call(link, obj({{"op", Json::str("link")}, {"dir", Json::str(tempfile("rdc-nonexistent"))}}));
        CHECK(!r.root.boolean("ok"));
    }
    // ---- camera_solve: depth fit & ViewProj decomposition ----
    {
        std::vector<std::pair<float, float>> samples;
        for (int i = 1; i <= 20; ++i) {
            float w = float(i) * 2.5f;
            samples.emplace_back(w, -0.001f * w + 0.1f);
        }
        samples.emplace_back(10.0f, 0.99f); // single outlier
        double a = 0, b = 0, err = 0;
        CHECK(rdc::cam::fitDepthLine(samples, a, b, err));
        CHECK(std::abs(a + 0.001) < 1e-4 && std::abs(b - 0.1) < 1e-4);

        const double aspect = 16.0 / 9.0, py = 1.73205, px = py / aspect, p20 = 0.01, p21 = -0.02, p22 = -0.001, p32 = 0.1;
        // Orthonormal camera rotation (yaw=0.4, pitch=-0.2)
        double cy = std::cos(0.4), sy = std::sin(0.4), cp = std::cos(-0.2), sp = std::sin(-0.2);
        double rx[3] = {cy, 0, -sy};
        double ry[3] = {-sy * sp, cp, -cy * sp};
        double rf[3] = {sy * cp, sp, cy * cp};
        float rm[16] = {};
        for (int row = 0; row < 3; ++row) {
            rm[row * 4 + 0] = float(px * rx[row] + p20 * rf[row]);
            rm[row * 4 + 1] = float(py * ry[row] + p21 * rf[row]);
            rm[row * 4 + 2] = float(p22 * rf[row]);
            rm[row * 4 + 3] = float(rf[row]);
        }
        rm[12] = 1.2f; rm[13] = -0.5f; rm[14] = float(p32); rm[15] = 5.0f;
        float outProj[6]{}, outBasis[9]{};
        bool hasBasis = false;
        CHECK(rdc::cam::decomposeProjectionFromCBuffer((const uint8_t *)rm, sizeof(rm), aspect, p22, p32, false, outProj, outBasis, hasBasis));
        CHECK(hasBasis);
        CHECK(std::abs(outProj[0] - px) < 1e-3 && std::abs(outProj[1] - py) < 1e-3);
        CHECK(std::abs(outProj[2] - p20) < 1e-3 && std::abs(outProj[3] - p21) < 1e-3);
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {
            double d = outBasis[i * 3 + 0] * outBasis[j * 3 + 0] + outBasis[i * 3 + 1] * outBasis[j * 3 + 1] + outBasis[i * 3 + 2] * outBasis[j * 3 + 2];
            CHECK(std::abs(d - double(i == j)) < 1e-4);
        }
        // Column-major layout (transpose of row-major)
        float cm[16] = {};
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) cm[c * 4 + r] = rm[r * 4 + c];
        float outProjCm[6]{}, outBasisCm[9]{};
        bool hasBasisCm = false;
        CHECK(rdc::cam::decomposeProjectionFromCBuffer((const uint8_t *)cm, sizeof(cm), aspect, p22, p32, false, outProjCm, outBasisCm, hasBasisCm));
        CHECK(hasBasisCm && std::abs(outProjCm[0] - px) < 1e-3 && std::abs(outProjCm[1] - py) < 1e-3);
    }
    // ---- importer: d3d12-depth-v1 finish + residual visibility patches ----
    {
        std::string d = tempfile("rdc-test-d3d12-depth-" + os::uuid());
        os::make_dirs(d);
        Json rep;
        jset(rep.root, "profile", Json::str("d3d12-depth-v1"));
        jset(rep.root, "frame", Json::num(7));
        jset(rep.root, "geometry", [] { auto a = Json::arr(); jpush(a, Json::num(4)); jpush(a, Json::num(3)); return a; }());
        os::write_text(os::join(d, "replay.json"), rep.dump(2));
        os::write_text(os::join(d, "capture.png"), "stub");
        std::vector<uint32_t> rgb10(2 + 12, 0); rgb10[0] = 4; rgb10[1] = 3;
        os::write_file(os::join(d, "capture.png.rgb10"), rgb10.data(), rgb10.size() * 4);
        float proj[6] = {1.f, 1.f, 0.f, 0.f, 0.f, 1.f};
        os::write_file(os::join(d, "camera.bin"), proj, sizeof(proj));
        std::vector<float> depth(12, 0.25f);
        os::write_file(os::join(d, "d3d12_depth.bin"), depth.data(), depth.size() * 4);
        std::vector<rdc::main_draw::Hit> hits(12);
        for (int i = 0; i < 12; ++i) hits[i] = {i < 4 ? 10u : 0u, i < 4 ? 1u : 0u, 0.25f};
        os::write_file(os::join(d, "main_hits.bin"), hits.data(), hits.size() * sizeof(rdc::main_draw::Hit));

        auto fin = call(importer, obj({{"op", Json::str("finish")}, {"dir", Json::str(d)},
            {"digest", Json::str("deadbeef")}, {"capture", Json::str("c.rdc")}}));
        CHECK(fin.root.boolean("ok"));
        CHECK(fin.root.string("profile") == "d3d12-depth-v1");
        CHECK(os::is_file(os::join(d, "geometry.gmap")));
        CHECK(os::is_file(os::join(d, "vis_patches.bin")));
        CHECK(!os::is_file(os::join(d, "d3d12_depth.bin")));
        CHECK(fin.root.object("visibilityPatch").number("triangles") == 6);
        os::fs::remove_all(os::path(d));
    }
    printf(failures ? "FAILED: %d\n" : "All tests passed (%d failures)\n", failures);
    return failures ? 1 : 0;
}
