#pragma once
// Dynamic C-entry loader for RenderDoc / TinecmaTool replay DLLs.
// Provides __imp_RENDERDOC_* import-table pointers so headers keep standard
// __declspec(dllimport) declarations without triggering MSVC C2526 on UDT returns.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <filesystem>
#include <stdexcept>
#include <string>

#include "renderdoc_replay.h"

namespace rdc::dynlink {

struct ApiTable {
    HMODULE mod = nullptr;
    bool d3d12Preloaded = false;
    bool d3d12CorePreloaded = false;
    decltype(&RENDERDOC_AllocArrayMem) allocArrayMem = nullptr;
    decltype(&RENDERDOC_FreeArrayMem) freeArrayMem = nullptr;
    decltype(&RENDERDOC_ResourceFormatName) resourceFormatName = nullptr;
    decltype(&RENDERDOC_InitialiseReplay) initialiseReplay = nullptr;
    decltype(&RENDERDOC_ShutdownReplay) shutdownReplay = nullptr;
    decltype(&RENDERDOC_OpenCaptureFile) openCaptureFile = nullptr;
    decltype(&RENDERDOC_LogMessage) logMessage = nullptr;
};

inline ApiTable &api() {
    static ApiTable t;
    return t;
}

inline void load_replay_library(const std::wstring &dllPath) {
    ApiTable &t = api();
    if (t.mod) return;
    t.d3d12Preloaded = GetModuleHandleW(L"d3d12.dll") != nullptr;
    t.d3d12CorePreloaded = GetModuleHandleW(L"D3D12Core.dll") != nullptr;
    std::filesystem::path p(dllPath);
    if (p.has_parent_path()) SetDllDirectoryW(p.parent_path().c_str());
    t.mod = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!t.mod) {
        DWORD err = GetLastError();
        throw std::runtime_error("LoadLibraryExW failed for replay DLL (Win32 error " + std::to_string(err) + ")");
    }
    auto req = [&](const char *name, auto &fn) {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(GetProcAddress(t.mod, name));
        if (!fn) throw std::runtime_error(std::string("Missing replay export: ") + name);
    };
    req("RENDERDOC_AllocArrayMem", t.allocArrayMem);
    req("RENDERDOC_FreeArrayMem", t.freeArrayMem);
    req("RENDERDOC_ResourceFormatName", t.resourceFormatName);
    req("RENDERDOC_InitialiseReplay", t.initialiseReplay);
    req("RENDERDOC_ShutdownReplay", t.shutdownReplay);
    req("RENDERDOC_OpenCaptureFile", t.openCaptureFile);
    t.logMessage = reinterpret_cast<decltype(t.logMessage)>(GetProcAddress(t.mod, "RENDERDOC_LogMessage"));
}

inline void *RENDERDOC_CC thunk_AllocArrayMem(uint64_t sz) {
    return api().allocArrayMem(sz);
}

inline void RENDERDOC_CC thunk_FreeArrayMem(void *mem) {
    if (api().freeArrayMem) api().freeArrayMem(mem);
}

inline void RENDERDOC_CC thunk_ResourceFormatName(const ResourceFormat &fmt, rdcstr &name) {
    api().resourceFormatName(fmt, name);
}

inline void RENDERDOC_CC thunk_InitialiseReplay(GlobalEnvironment globalEnv, const rdcarray<rdcstr> &args) {
    api().initialiseReplay(globalEnv, args);
}

inline void RENDERDOC_CC thunk_ShutdownReplay() {
    if (api().shutdownReplay) api().shutdownReplay();
}

inline ICaptureFile *RENDERDOC_CC thunk_OpenCaptureFile() {
    return api().openCaptureFile();
}

inline void RENDERDOC_CC thunk_LogMessage(LogType type, const rdcstr &project,
                                          const rdcstr &file, uint32_t line, const rdcstr &text) {
    if (api().logMessage) api().logMessage(type, project, file, line, text);
}

} // namespace rdc::dynlink

extern "C" {
void *__imp_RENDERDOC_AllocArrayMem = reinterpret_cast<void *>(&rdc::dynlink::thunk_AllocArrayMem);
void *__imp_RENDERDOC_FreeArrayMem = reinterpret_cast<void *>(&rdc::dynlink::thunk_FreeArrayMem);
void *__imp_RENDERDOC_ResourceFormatName = reinterpret_cast<void *>(&rdc::dynlink::thunk_ResourceFormatName);
void *__imp_RENDERDOC_InitialiseReplay = reinterpret_cast<void *>(&rdc::dynlink::thunk_InitialiseReplay);
void *__imp_RENDERDOC_ShutdownReplay = reinterpret_cast<void *>(&rdc::dynlink::thunk_ShutdownReplay);
void *__imp_RENDERDOC_OpenCaptureFile = reinterpret_cast<void *>(&rdc::dynlink::thunk_OpenCaptureFile);
void *__imp_RENDERDOC_LogMessage = reinterpret_cast<void *>(&rdc::dynlink::thunk_LogMessage);
}
