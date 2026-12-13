#pragma once
// Windows-only helpers shared by every module (header-only, no ABI crossing).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <shlwapi.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
namespace rdc {
namespace os {
namespace fs = std::filesystem;

inline std::string utf8(const std::wstring &s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
inline std::wstring wide(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring r(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n);
    return r;
}
inline fs::path path(const std::string &s) { return fs::path(wide(s)); }
inline std::string str(const fs::path &p) { return utf8(p.native()); }
inline std::string join(const std::string &a, const std::string &b) { return str(path(a) / path(b)); }
inline std::string dirname(const std::string &p) { return str(path(p).parent_path()); }
inline std::string filename(const std::string &p) { return str(path(p).filename()); }
inline std::string env(const char *name) {
    DWORD n = GetEnvironmentVariableA(name, nullptr, 0);
    if (!n) return {};
    std::string s(n - 1, '\0');
    GetEnvironmentVariableA(name, s.data(), n);
    return s;
}
inline std::string exe_dir() {
    std::wstring p(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, p.data(), (DWORD)p.size());
    p.resize(n);
    return str(fs::path(p).parent_path());
}
inline uint64_t file_size(const std::string &p) {
    std::error_code ec; auto n = fs::file_size(path(p), ec);
    return ec ? 0 : n;
}
inline bool is_file(const std::string &p) { std::error_code ec; return fs::is_regular_file(path(p), ec); }
inline bool is_dir(const std::string &p) { std::error_code ec; return fs::is_directory(path(p), ec); }
inline bool exists(const std::string &p) { std::error_code ec; return fs::exists(path(p), ec); }
inline bool remove_file(const std::string &p) { std::error_code ec; return fs::remove(path(p), ec); }
inline bool make_dirs(const std::string &p) { std::error_code ec; fs::create_directories(path(p), ec); return !ec; }
inline bool rename_replace(const std::string &a, const std::string &b) {
    return MoveFileExW(path(a).c_str(), path(b).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
inline std::vector<std::string> list_dir(const std::string &p, const std::string &suffix = {}) {
    std::vector<std::string> out; std::error_code ec;
    for (auto &e : fs::directory_iterator(path(p), ec)) {
        auto s = str(e.path().filename());
        if (suffix.empty() || s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0)
            out.push_back(str(e.path()));
    }
    return out;
}
inline std::vector<uint8_t> read_file(const std::string &p) {
    std::ifstream f(path(p), std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p);
    f.seekg(0, std::ios::end); auto n = (size_t)f.tellg(); f.seekg(0);
    std::vector<uint8_t> b(n);
    if (n && !f.read((char *)b.data(), n)) throw std::runtime_error("short read " + p);
    return b;
}
inline std::string read_text(const std::string &p) {
    auto b = read_file(p); return std::string(b.begin(), b.end());
}
inline void write_file(const std::string &p, const void *data, size_t n) {
    std::ofstream f(path(p), std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("cannot write " + p);
    if (n && !f.write((const char *)data, n)) throw std::runtime_error("short write " + p);
}
inline void write_text(const std::string &p, const std::string &s) { write_file(p, s.data(), s.size()); }
inline std::string sha256_file(const std::string &p) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) throw std::runtime_error("BCryptOpenAlgorithmProvider");
    BCRYPT_HASH_HANDLE h = nullptr;
    DWORD obj = 0, len = 0;
    BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&obj, sizeof obj, &len, 0);
    std::vector<uint8_t> objbuf(obj);
    BCryptCreateHash(alg, &h, objbuf.data(), obj, nullptr, 0, 0);
    std::ifstream f(path(p), std::ios::binary);
    if (!f) { BCryptDestroyHash(h); BCryptCloseAlgorithmProvider(alg, 0); throw std::runtime_error("cannot open " + p); }
    std::vector<char> buf(1 << 20);
    while (f) { f.read(buf.data(), (std::streamsize)buf.size()); auto n = f.gcount(); if (n > 0) BCryptHashData(h, (PUCHAR)buf.data(), (ULONG)n, 0); }
    std::vector<uint8_t> digest(32);
    BCryptFinishHash(h, digest.data(), 32, 0);
    BCryptDestroyHash(h); BCryptCloseAlgorithmProvider(alg, 0);
    static const char *hex = "0123456789abcdef";
    std::string s; for (uint8_t c : digest) { s += hex[c >> 4]; s += hex[c & 15]; }
    return s;
}
inline std::wstring quote_arg(const std::wstring &s) {
    std::wstring o = L"\""; size_t sl = 0;
    for (wchar_t c : s) {
        if (c == L'\\') { ++sl; continue; }
        if (c == L'"') o.append(sl + 1, L'\\');
        o.append(sl, L'\\'); sl = 0; o += c;
    }
    o.append(2 * sl, L'\\'); return o + L"\"";
}
struct Process {
    bool ok = false; int code = 0; std::string output, error;
};
// Run a child with hidden window; capture stdout into `outFile` if non-empty.
inline Process run(const std::wstring &exe, const std::wstring &args, const std::string &outFile = {},
                   const std::vector<std::pair<std::string, std::string>> &envVars = {}, DWORD timeoutMs = INFINITE) {
    Process r;
    std::wstring cmd = quote_arg(exe) + L" " + args;
    for (auto &kv : envVars) SetEnvironmentVariableW(wide(kv.first).c_str(), wide(kv.second).c_str());
    STARTUPINFOW si{sizeof(si)}; si.dwFlags |= STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!outFile.empty()) {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE h = CreateFileW(path(outFile).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) { si.dwFlags |= STARTF_USESTDHANDLES; si.hStdOutput = h; si.hStdError = h; si.hStdInput = nullptr; }
    }
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, outFile.empty() ? FALSE : TRUE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { r.error = "CreateProcessW failed"; return r; }
    if (si.hStdOutput) CloseHandle(si.hStdOutput);
    CloseHandle(pi.hThread);
    DWORD w = WaitForSingleObject(pi.hProcess, timeoutMs);
    if (w == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); r.error = "timeout"; }
    GetExitCodeProcess(pi.hProcess, (DWORD *)&r.code);
    CloseHandle(pi.hProcess);
    r.ok = true; return r;
}
inline std::string uuid() {
    UUID u; UuidCreate(&u); RPC_WSTR s = nullptr; UuidToStringW(&u, &s);
    std::string out = utf8((wchar_t *)s); RpcStringFreeW(&s);
    out.erase(std::remove(out.begin(), out.end(), '-'), out.end());
    return out;
}
inline std::string lower(std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); }); return s; }
inline bool starts_with(const std::string &s, const std::string &p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
inline bool ends_with(const std::string &s, const std::string &p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
inline std::string replace_suffix(const std::string &p, const std::string &s) { return str(path(p).replace_extension(wide(s))); }
inline std::string suffix(const std::string &p) { return utf8(path(p).extension().native()); }
} // namespace os
} // namespace rdc
