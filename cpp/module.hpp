#pragma once
#include "json.hpp"
#include "os.hpp"
#include "rdc_abi.h"
#include <functional>
// Each module defines RDC_EXPORTS and calls RDC_MODULE(name, handler).
namespace rdc {
inline thread_local std::string g_reply;
inline const char *reply(Json::Value v) { g_reply = Json{.root = std::move(v)}.dump(); return g_reply.c_str(); }
inline const char *error(const std::string &e) {
    Json::Value v = Json::obj(); jset(v, "ok", Json::boolean_(false)); jset(v, "error", Json::str(e)); return reply(std::move(v));
}
inline Json request(const char *text) { return Json::parse(text ? text : "{}"); }
inline const char *dispatch(const char *text, const std::function<Json::Value(const Json &)> &fn) {
    try { return reply(fn(request(text))); }
    catch (const std::exception &e) { return error(e.what()); }
    catch (...) { return error("unknown exception"); }
}
} // namespace rdc
#define RDC_MODULE(symbol, handler) \
    extern "C" __declspec(dllexport) const char *__cdecl symbol(const char *request) { \
        return rdc::dispatch(request, handler); \
    }
