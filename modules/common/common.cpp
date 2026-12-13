#include "module.hpp"
// PNG decoding via Windows Imaging Component (no external deps).
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>

using namespace rdc;
using Microsoft::WRL::ComPtr;

struct Rgb10 { uint32_t w, h; std::vector<uint32_t> px; };

static Rgb10 png10(const std::string &file) {
    struct ComScope {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~ComScope() { if (hr == S_OK || hr == S_FALSE) CoUninitialize(); }
    } com;
    if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE)
        throw std::runtime_error("COM init failed");
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        throw std::runtime_error("WIC unavailable");
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(factory->CreateDecoderFromFilename(os::path(file).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)))
        throw std::runtime_error("cannot decode " + file);
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) throw std::runtime_error("PNG frame");
    UINT w = 0, h = 0; frame->GetSize(&w, &h);
    if (!w || !h || uint64_t(w) * h > 32'000'000) throw std::runtime_error("PNG dimensions");
    ComPtr<IWICFormatConverter> conv;
    factory->CreateFormatConverter(&conv);
    conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut);
    std::vector<uint32_t> rgba(size_t(w) * h);
    conv->CopyPixels(nullptr, w * 4, (UINT)rgba.size() * 4, (BYTE *)rgba.data());
    Rgb10 r{w, h, {}};
    r.px.reserve(rgba.size());
    for (uint32_t c : rgba) {
        uint32_t a = (c >> 24) & 255, b = (c >> 16) & 255, g = (c >> 8) & 255, rr = c & 255;
        // Pack RGB as 10:10:10, discarding the alpha channel.
        if (a < 255) { rr = uint32_t(rr * a / 255.0 + .5); g = uint32_t(g * a / 255.0 + .5); b = uint32_t(b * a / 255.0 + .5); }
        r.px.push_back((std::min(1023u, (rr * 1023u + 127) / 255u)) | (std::min(1023u, (g * 1023u + 127) / 255u) << 10) | (std::min(1023u, (b * 1023u + 127) / 255u) << 20));
    }
    return r;
}

static Json::Value handle(const Json &q) {
    std::string op = q.root.string("op");
    Json::Value v = Json::obj();
    if (op == "sha256") {
        jset(v, "value", Json::str(os::sha256_file(q.root.string("path"))));
    } else if (op == "readText") {
        jset(v, "value", Json::str(os::read_text(q.root.string("path"))));
    } else if (op == "writeText") {
        os::write_text(q.root.string("path"), q.root.string("value")); jset(v, "ok", Json::boolean_(true));
    } else if (op == "exists") {
        jset(v, "value", Json::boolean_(os::exists(q.root.string("path"))));
    } else if (op == "isFile") {
        jset(v, "value", Json::boolean_(os::is_file(q.root.string("path"))));
    } else if (op == "fileSize") {
        jset(v, "value", Json::num((double)os::file_size(q.root.string("path"))));
    } else if (op == "listDir") {
        auto a = Json::arr(); for (auto &f : os::list_dir(q.root.string("path"), q.root.string("suffix"))) jpush(a, Json::str(f));
        jset(v, "files", std::move(a));
    } else if (op == "png10") {
        auto r = png10(q.root.string("path"));
        std::vector<uint8_t> out;
        out.insert(out.end(), (uint8_t *)&r.w, (uint8_t *)&r.w + 4);
        out.insert(out.end(), (uint8_t *)&r.h, (uint8_t *)&r.h + 4);
        out.insert(out.end(), (uint8_t *)r.px.data(), (uint8_t *)r.px.data() + r.px.size() * 4);
        os::write_file(q.root.string("out"), out.data(), out.size());
        jset(v, "width", Json::num(r.w)); jset(v, "height", Json::num(r.h));
    } else if (op == "uuid") {
        jset(v, "value", Json::str(os::uuid()));
    } else if (op == "run") {
        std::wstring args;
        for (auto &a : q.root.array("args")) args += (args.empty() ? L"" : L" ") + os::quote_arg(os::wide(a.str));
        std::vector<std::pair<std::string, std::string>> env;
        auto &e = q.root.object("env");
        for (auto &kv : e.obj) if (kv.second.kind == Json::Value::Kind::String) env.emplace_back(kv.first, kv.second.str);
        auto r = os::run(os::wide(q.root.string("exe")), args, q.root.string("outFile"), env,
                         (DWORD)q.root.number("timeoutMs", (double)INFINITE));
        jset(v, "code", Json::num(r.code)); jset(v, "ok", Json::boolean_(r.ok && r.code == 0));
        if (!r.error.empty()) jset(v, "error", Json::str(r.error));
    } else if (op == "removeFile") {
        jset(v, "value", Json::boolean_(os::remove_file(q.root.string("path"))));
    } else if (op == "rename") {
        jset(v, "value", Json::boolean_(os::rename_replace(q.root.string("from"), q.root.string("to"))));
    } else if (op == "json") {
        jset(v, "value", Json::str(Json::parse(os::read_text(q.root.string("path"))).dump(q.root.has("indent") ? (int)q.root.number("indent") : 0)));
    } else {
        throw std::runtime_error("unknown common op: " + op);
    }
    if (!v.find("ok")) jset(v, "ok", Json::boolean_(true));
    return v;
}
RDC_MODULE(rdc_common, handle)
