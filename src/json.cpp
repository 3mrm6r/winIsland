#include "json.h"
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cmath>

namespace json {

Value Value::MakeNumber(double d) {
    Value v;
    v.type = Type::Number;
    char buf[40];
    if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9e15)
        snprintf(buf, sizeof(buf), "%lld", (long long)d);
    else
        snprintf(buf, sizeof(buf), "%.10g", d);
    v.num = buf;
    return v;
}

Value* Value::Find(std::string_view key) {
    if (type != Type::Object) return nullptr;
    for (auto& kv : obj)
        if (kv.first == key) return &kv.second;
    return nullptr;
}

const Value* Value::Find(std::string_view key) const {
    if (type != Type::Object) return nullptr;
    for (auto& kv : obj)
        if (kv.first == key) return &kv.second;
    return nullptr;
}

Value& Value::operator[](std::string_view key) {
    if (type != Type::Object) { *this = Value(); type = Type::Object; }
    if (Value* f = Find(key)) return *f;
    obj.emplace_back(std::string(key), Value{});
    return obj.back().second;
}

void Value::Erase(std::string_view key) {
    if (type != Type::Object) return;
    for (size_t i = 0; i < obj.size(); ++i)
        if (obj[i].first == key) { obj.erase(obj.begin() + i); return; }
}

double Value::Num(double def) const {
    if (type == Type::Number) return strtod(num.c_str(), nullptr);
    if (type == Type::Bool) return b ? 1 : 0;
    return def;
}

namespace {

struct Parser {
    const char* p;
    const char* e;

    void Ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }

    bool Lit(const char* s) {
        size_t n = strlen(s);
        if ((size_t)(e - p) >= n && memcmp(p, s, n) == 0) { p += n; return true; }
        return false;
    }

    bool Hex4(unsigned& v) {
        if (e - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }

    static void Utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }

    bool Str(std::string& out) {
        if (p >= e || *p != '"') return false;
        ++p;
        while (p < e) {
            const char* run = p;
            while (p < e && *p != '"' && *p != '\\') ++p;
            out.append(run, p);
            if (p >= e) return false;
            char c = *p++;
            if (c == '"') return true;
            if (p >= e) return false;
            char x = *p++;
            switch (x) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp;
                    if (!Hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        unsigned lo;
                        if (!Hex4(lo)) return false;
                        if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else { Utf8(out, cp); cp = lo; }
                    }
                    Utf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool Val(Value& v, int depth) {
        if (depth > 256) return false;
        Ws();
        if (p >= e) return false;
        char c = *p;
        if (c == '{') {
            ++p;
            v.type = Type::Object;
            Ws();
            if (p < e && *p == '}') { ++p; return true; }
            for (;;) {
                Ws();
                std::string k;
                if (!Str(k)) return false;
                Ws();
                if (p >= e || *p != ':') return false;
                ++p;
                v.obj.emplace_back(std::move(k), Value{});
                if (!Val(v.obj.back().second, depth + 1)) return false;
                Ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == '}') { ++p; return true; }
                return false;
            }
        }
        if (c == '[') {
            ++p;
            v.type = Type::Array;
            Ws();
            if (p < e && *p == ']') { ++p; return true; }
            for (;;) {
                v.arr.emplace_back();
                if (!Val(v.arr.back(), depth + 1)) return false;
                Ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == ']') { ++p; return true; }
                return false;
            }
        }
        if (c == '"') { v.type = Type::String; return Str(v.str); }
        if (Lit("true")) { v.type = Type::Bool; v.b = true; return true; }
        if (Lit("false")) { v.type = Type::Bool; v.b = false; return true; }
        if (Lit("null")) { v.type = Type::Null; return true; }
        const char* s = p;
        if (p < e && *p == '-') ++p;
        while (p < e && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-')) ++p;
        if (p == s) return false;
        v.type = Type::Number;
        v.num.assign(s, p);
        return true;
    }
};

void Esc(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            case '\b': o += "\\b"; break;
            case '\f': o += "\\f"; break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
                else o += (char)c;
        }
    }
    o += '"';
}

void Indent(std::string& o, int lvl) { o.append((size_t)lvl * 2, ' '); }

void Ser(std::string& o, const Value& v, int lvl) {
    switch (v.type) {
        case Type::Null: o += "null"; break;
        case Type::Bool: o += v.b ? "true" : "false"; break;
        case Type::Number: o += v.num.empty() ? "0" : v.num; break;
        case Type::String: Esc(o, v.str); break;
        case Type::Array:
            if (v.arr.empty()) { o += "[]"; break; }
            o += "[\n";
            for (size_t i = 0; i < v.arr.size(); ++i) {
                Indent(o, lvl + 1);
                Ser(o, v.arr[i], lvl + 1);
                if (i + 1 < v.arr.size()) o += ',';
                o += '\n';
            }
            Indent(o, lvl);
            o += ']';
            break;
        case Type::Object:
            if (v.obj.empty()) { o += "{}"; break; }
            o += "{\n";
            for (size_t i = 0; i < v.obj.size(); ++i) {
                Indent(o, lvl + 1);
                Esc(o, v.obj[i].first);
                o += ": ";
                Ser(o, v.obj[i].second, lvl + 1);
                if (i + 1 < v.obj.size()) o += ',';
                o += '\n';
            }
            Indent(o, lvl);
            o += '}';
            break;
    }
}

}  // namespace

bool Parse(std::string_view text, Value& out) {
    out = Value();
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        text.remove_prefix(3);
    Parser ps{text.data(), text.data() + text.size()};
    if (!ps.Val(out, 0)) return false;
    ps.Ws();
    return ps.p == ps.e;
}

static void SerC(std::string& o, const Value& v) {
    switch (v.type) {
        case Type::Null: o += "null"; break;
        case Type::Bool: o += v.b ? "true" : "false"; break;
        case Type::Number: o += v.num.empty() ? "0" : v.num; break;
        case Type::String: Esc(o, v.str); break;
        case Type::Array:
            o += '[';
            for (size_t i = 0; i < v.arr.size(); ++i) { if (i) o += ','; SerC(o, v.arr[i]); }
            o += ']';
            break;
        case Type::Object:
            o += '{';
            for (size_t i = 0; i < v.obj.size(); ++i) {
                if (i) o += ',';
                Esc(o, v.obj[i].first);
                o += ':';
                SerC(o, v.obj[i].second);
            }
            o += '}';
            break;
    }
}

std::string SerializeCompact(const Value& v) {
    std::string o;
    SerC(o, v);
    return o;
}

std::string Serialize(const Value& v) {
    std::string o;
    Ser(o, v, 0);
    o += '\n';
    return o;
}

}  // namespace json
