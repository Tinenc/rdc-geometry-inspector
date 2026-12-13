#pragma once
// Stable C ABI between RdcInspector.exe and its module DLLs.
// Every call takes UTF-8 JSON in, returns a malloc-free UTF-8 JSON string
// out: {"ok":true,...} or {"ok":false,"error":"..."}.
// The returned pointer belongs to the module's thread-local buffer and stays
// valid until the next call on the same thread.
#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define RDC_CALL __cdecl
#ifdef RDC_EXPORT
#define RDC_API __declspec(dllexport)
#else
#define RDC_API
#endif
#else
#define RDC_CALL
#define RDC_API
#endif

typedef const char *(RDC_CALL *rdc_fn)(const char *request_json);

// common.dll
RDC_API const char *RDC_CALL rdc_common(const char *request);
// replay.dll   {"capture":..., "out":..., "renderdocDir":..., "axesOnly":bool, "wire":bool}
RDC_API const char *RDC_CALL rdc_replay(const char *request);
// importer.dll {"op":"prepare"|"context"|"visibilityPatches"|"decode", ...}
RDC_API const char *RDC_CALL rdc_import(const char *request);
// assets.dll   {"op":"catalog"|"canonicalFile"|"resolve", ...}
RDC_API const char *RDC_CALL rdc_assets(const char *request);
// link.dll     {"op":"link", "dir":...}  (former LinkTriangles.exe)
RDC_API const char *RDC_CALL rdc_link(const char *request);
// scene.dll    {"dataset":...,"session":...,"capture":...,"shaderDir":...,"args":[...],"quiet":bool}
RDC_API const char *RDC_CALL rdc_scene(const char *request);

#ifdef __cplusplus
}
#endif
