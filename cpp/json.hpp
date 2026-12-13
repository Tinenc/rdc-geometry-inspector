#pragma once
// Minimal JSON reader/writer: objects, arrays, strings, numbers, bool, null.
// Sufficient for cache manifests, replay metadata and module requests.
#include <cstdint>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace rdc {

struct Json {
    struct Value {
        enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
        bool b = false;
        double num = 0;
        std::string str;
        std::vector<Value> arr;
        std::vector<std::pair<std::string, Value>> obj;
        const Value *find(const std::string &key) const {
            for (auto &kv : obj) if (kv.first == key) return &kv.second;
            return nullptr;
        }
        bool has(const std::string &key) const { return find(key) != nullptr; }
        std::string string(const std::string &key, std::string d = {}) const {
            auto v = find(key); return v && v->kind == Kind::String ? v->str : d;
        }
        double number(const std::string &key, double d = 0) const {
            auto v = find(key); return v && v->kind == Kind::Number ? v->num : d;
        }
        bool boolean(const std::string &key, bool d = false) const {
            auto v = find(key); return v && v->kind == Kind::Bool ? v->b : d;
        }
        const std::vector<Value> &array(const std::string &key) const {
            static const std::vector<Value> empty;
            auto v = find(key); return v && v->kind == Kind::Array ? v->arr : empty;
        }
        const Value &object(const std::string &key) const {
            static const Value empty;
            auto v = find(key); return v && v->kind == Kind::Object ? *v : empty;
        }
    };
    Value root;

    static Value null() { return {}; }
    static Value boolean_(bool b) { Value v; v.kind = Value::Kind::Bool; v.b = b; return v; }
    static Value str(std::string s) { Value v; v.kind = Value::Kind::String; v.str = std::move(s); return v; }
    static Value num(double n) { Value v; v.kind = Value::Kind::Number; v.num = n; return v; }
    static Value arr() { Value v; v.kind = Value::Kind::Array; return v; }
    static Value obj() { Value v; v.kind = Value::Kind::Object; return v; }
    static Value &set(Value &v, const std::string &key, Value x) {
        v.kind = Value::Kind::Object;
        for (auto &kv : v.obj) if (kv.first == key) { kv.second = std::move(x); return v; }
        v.obj.emplace_back(key, std::move(x)); return v;
    }
    static Value &push(Value &v, Value x) { v.kind = Value::Kind::Array; v.arr.push_back(std::move(x)); return v; }

    static Json parse(const std::string &text) {
        size_t i = 0;
        auto ws = [&] { while (i < text.size() && (uint8_t)text[i] <= ' ') ++i; };
        auto fail = [&](const char *m) -> Value { throw std::runtime_error(std::string("JSON: ") + m + " at " + std::to_string(i)); };
        auto value = [&](auto &&self) -> Value {
            ws(); if (i >= text.size()) return fail("unexpected end");
            char c = text[i];
            if (c == '{') {
                Value v = obj(); ++i; ws();
                if (i < text.size() && text[i] == '}') { ++i; return v; }
                for (;;) {
                    ws(); if (i >= text.size() || text[i] != '"') return fail("expected key");
                    std::string key = string_(text, i);
                    ws(); if (i >= text.size() || text[i] != ':') return fail("expected colon"); ++i;
                    set(v, key, self(self));
                    ws(); if (i < text.size() && text[i] == ',') { ++i; continue; }
                    if (i < text.size() && text[i] == '}') { ++i; return v; }
                    return fail("expected comma or }");
                }
            }
            if (c == '[') {
                Value v = arr(); ++i; ws();
                if (i < text.size() && text[i] == ']') { ++i; return v; }
                for (;;) {
                    push(v, self(self));
                    ws(); if (i < text.size() && text[i] == ',') { ++i; continue; }
                    if (i < text.size() && text[i] == ']') { ++i; return v; }
                    return fail("expected comma or ]");
                }
            }
            if (c == '"') return str(string_(text, i));
            if (c == 't' && text.compare(i, 4, "true") == 0) { i += 4; return boolean_(true); }
            if (c == 'f' && text.compare(i, 5, "false") == 0) { i += 5; return boolean_(false); }
            if (c == 'n' && text.compare(i, 4, "null") == 0) { i += 4; return null(); }
            if (c == '-' || (c >= '0' && c <= '9')) {
                size_t j = i;
                if (text[j] == '-') ++j;
                while (j < text.size() && text[j] >= '0' && text[j] <= '9') ++j;
                if (j < text.size() && text[j] == '.') { ++j; while (j < text.size() && text[j] >= '0' && text[j] <= '9') ++j; }
                if (j < text.size() && (text[j] == 'e' || text[j] == 'E')) {
                    ++j; if (j < text.size() && (text[j] == '+' || text[j] == '-')) ++j;
                    while (j < text.size() && text[j] >= '0' && text[j] <= '9') ++j;
                }
                std::string s = text.substr(i, j - i); i = j;
                return num(std::stod(s));
            }
            return fail("unexpected character");
        };
        Json j; j.root = value(value); return j;
    }
    static std::string string_(const std::string &text, size_t &i) {
        std::string out; ++i;
        while (i < text.size()) {
            char c = text[i++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            if (i >= text.size()) throw std::runtime_error("JSON: bad escape");
            char e = text[i++];
            switch (e) {
                case '"': out += '"'; break; case '\\': out += '\\'; break;
                case '/': out += '/'; break; case 'b': out += '\b'; break;
                case 'f': out += '\f'; break; case 'n': out += '\n'; break;
                case 'r': out += '\r'; break; case 't': out += '\t'; break;
                case 'u': {
                    if (i + 4 > text.size()) throw std::runtime_error("JSON: bad unicode");
                    unsigned cp = std::stoul(text.substr(i, 4), nullptr, 16); i += 4;
                    if (cp >= 0xd800 && cp <= 0xdbff && i + 6 <= text.size() && text[i] == '\\' && text[i + 1] == 'u') {
                        unsigned lo = std::stoul(text.substr(i + 2, 4), nullptr, 16);
                        if (lo >= 0xdc00 && lo <= 0xdfff) { cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00); i += 6; }
                    }
                    if (cp < 0x80) out += char(cp);
                    else if (cp < 0x800) { out += char(0xc0 | cp >> 6); out += char(0x80 | (cp & 63)); }
                    else if (cp < 0x10000) { out += char(0xe0 | cp >> 12); out += char(0x80 | (cp >> 6 & 63)); out += char(0x80 | (cp & 63)); }
                    else { out += char(0xf0 | cp >> 18); out += char(0x80 | (cp >> 12 & 63)); out += char(0x80 | (cp >> 6 & 63)); out += char(0x80 | (cp & 63)); }
                    break;
                }
                default: throw std::runtime_error("JSON: unknown escape");
            }
        }
        throw std::runtime_error("JSON: unterminated string");
    }
    static void escape(std::string &out, const std::string &s) {
        out += '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break; case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break; case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break; case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
                    else out += char(c);
            }
        }
        out += '"';
    }
    static void dump(std::string &out, const Value &v, int indent, int depth) {
        auto pad = [&](int d) { if (indent) { out += '\n'; out.append(d * indent, ' '); } };
        switch (v.kind) {
            case Value::Kind::Null: out += "null"; break;
            case Value::Kind::Bool: out += v.b ? "true" : "false"; break;
            case Value::Kind::Number: {
                char b[64];
                if (std::isfinite(v.num) && v.num == std::floor(v.num) && std::abs(v.num) < 1e15) snprintf(b, sizeof b, "%.0f", v.num);
                else snprintf(b, sizeof b, "%.17g", v.num);
                out += b; break;
            }
            case Value::Kind::String: escape(out, v.str); break;
            case Value::Kind::Array: {
                out += '[';
                for (size_t i = 0; i < v.arr.size(); ++i) {
                    if (i) out += ','; pad(depth + 1); dump(out, v.arr[i], indent, depth + 1);
                }
                if (!v.arr.empty()) pad(depth); out += ']'; break;
            }
            case Value::Kind::Object: {
                out += '{';
                for (size_t i = 0; i < v.obj.size(); ++i) {
                    if (i) out += ','; pad(depth + 1); escape(out, v.obj[i].first); out += ':';
                    if (indent) out += ' ';
                    dump(out, v.obj[i].second, indent, depth + 1);
                }
                if (!v.obj.empty()) pad(depth); out += '}'; break;
            }
        }
    }
    std::string dump(int indent = 0) const { std::string s; dump(s, root, indent, 0); return s; }
    Value &operator[](const std::string &key) {
        for (auto &kv : root.obj) if (kv.first == key) return kv.second;
        root.kind = Value::Kind::Object;
        root.obj.emplace_back(key, Value{});
        return root.obj.back().second;
    }
};

inline Json::Value &jset(Json::Value &v, const std::string &k, Json::Value x) { return Json::set(v, k, std::move(x)); }
inline Json::Value &jpush(Json::Value &v, Json::Value x) { return Json::push(v, std::move(x)); }

} // namespace rdc
