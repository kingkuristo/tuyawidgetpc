// A small JSON reader and writer: just what the app needs.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::map<std::string, Json> o;

    Json() {}
    Json(bool v) : type(Bool), b(v) {}
    Json(int v) : type(Number), n(v) {}
    Json(double v) : type(Number), n(v) {}
    Json(const char* v) : type(String), s(v) {}
    Json(const std::string& v) : type(String), s(v) {}
    static Json array() { Json j; j.type = Array; return j; }
    static Json object() { Json j; j.type = Object; return j; }

    bool has(const std::string& k) const { return type == Object && o.count(k); }
    const Json& operator[](const std::string& k) const {
        static const Json none;
        auto it = o.find(k);
        return it == o.end() ? none : it->second;
    }
    Json& set(const std::string& k, const Json& v) { type = Object; o[k] = v; return *this; }
    // Tuya sends some numbers as text, so both forms are accepted
    std::string str(const std::string& other = "") const {
        if (type == String) return s;
        if (type == Number) { char t[32]; snprintf(t, sizeof t, "%.10g", n); return t; }
        return other;
    }
    int num(int other = 0) const {
        if (type == Number) return n > -2e9 && n < 2e9 ? int(n) : other;
        if (type == String && !s.empty()) return atoi(s.c_str());
        return other;
    }
    bool truth(bool other = false) const { return type == Bool ? b : other; }

    std::string dump() const {
        switch (type) {
        case Null: return "null";
        case Bool: return b ? "true" : "false";
        case Number: return str();
        case String: return quote(s);
        case Array: { std::string r = "["; for (auto& v : a) { if (r.size() > 1) r += ","; r += v.dump(); } return r + "]"; }
        case Object: { std::string r = "{"; for (auto& v : o) { if (r.size() > 1) r += ","; r += quote(v.first) + ":" + v.second.dump(); } return r + "}"; }
        }
        return "null";
    }
    static std::string quote(const std::string& v) {
        std::string r = "\"";
        for (unsigned char c : v) {
            if (c == '"' || c == '\\') { r += '\\'; r += char(c); }
            else if (c < 32) { char t[8]; snprintf(t, sizeof t, "\\u%04x", c); r += t; }
            else r += char(c);
        }
        return r + "\"";
    }
    static bool parse(const std::string& text, Json& out) {
        size_t i = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        if (!value(text, i, out, 0)) return false;
        while (i < text.size() && (space(text[i]) || text[i] == 0)) i++;
        return i == text.size();
    }

private:
    static bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
    static void skip(const std::string& t, size_t& i) { while (i < t.size() && space(t[i])) i++; }
    static bool hex4(const std::string& t, size_t& i, unsigned& v) {
        if (i + 4 > t.size()) return false;
        v = 0;
        for (int k = 0; k < 4; k++) {
            char c = t[i++];
            v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99);
            if (v > 0xFFFF) return false;
        }
        return true;
    }
    static bool text(const std::string& t, size_t& i, std::string& out) {
        if (i >= t.size() || t[i] != '"') return false;
        for (i++; i < t.size(); i++) {
            char c = t[i];
            if (c == '"') { i++; return true; }
            if (c != '\\') { out += c; continue; }
            if (++i >= t.size()) return false;
            switch (t[i]) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                unsigned u, v;
                if (!hex4(t, ++i, u)) return false;
                if (u >= 0xD800 && u < 0xDC00 && i + 6 <= t.size() && t[i] == '\\' && t[i + 1] == 'u') {
                    i += 2;
                    if (!hex4(t, i, v)) return false;
                    u = 0x10000 + ((u - 0xD800) << 10) + ((v - 0xDC00) & 0x3FF);
                }
                i--;
                if (u < 0x80) out += char(u);
                else if (u < 0x800) { out += char(0xC0 | u >> 6); out += char(0x80 | (u & 63)); }
                else if (u < 0x10000) { out += char(0xE0 | u >> 12); out += char(0x80 | (u >> 6 & 63)); out += char(0x80 | (u & 63)); }
                else { out += char(0xF0 | u >> 18); out += char(0x80 | (u >> 12 & 63)); out += char(0x80 | (u >> 6 & 63)); out += char(0x80 | (u & 63)); }
                break;
            }
            default: out += t[i];
            }
        }
        return false;
    }
    static bool value(const std::string& t, size_t& i, Json& out, int depth) {
        skip(t, i);
        if (i >= t.size() || depth > 40) return false;
        char c = t[i];
        if (c == '"') { out.type = String; return text(t, i, out.s); }
        if (c == '{' || c == '[') {
            bool obj = c == '{';
            out.type = obj ? Object : Array;
            i++; skip(t, i);
            if (i < t.size() && t[i] == (obj ? '}' : ']')) { i++; return true; }
            while (true) {
                std::string key;
                if (obj) { skip(t, i); if (!text(t, i, key)) return false; skip(t, i); if (i >= t.size() || t[i++] != ':') return false; }
                Json v;
                if (!value(t, i, v, depth + 1)) return false;
                if (obj) out.o[key] = v; else out.a.push_back(v);
                skip(t, i);
                if (i >= t.size()) return false;
                char e = t[i++];
                if (e == (obj ? '}' : ']')) return true;
                if (e != ',') return false;
            }
        }
        if (!t.compare(i, 4, "true")) { i += 4; out = Json(true); return true; }
        if (!t.compare(i, 5, "false")) { i += 5; out = Json(false); return true; }
        if (!t.compare(i, 4, "null")) { i += 4; return true; }
        const char* start = t.c_str() + i; char* end = nullptr;
        if (c != '-' && (c < '0' || c > '9')) return false;
        out = Json(strtod(start, &end));
        i += end - start;
        return end != start;
    }
};
