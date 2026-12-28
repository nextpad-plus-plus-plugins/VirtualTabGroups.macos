// VirtualTabGroups.macos — minimal JSON parser implementation.

#include "VtgJson.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vtg {

namespace {

struct Parser {
    const char *p;
    const char *end;

    void skipWs() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    }

    bool parseValue(JValue &out) {
        skipWs();
        if (p >= end) return false;
        switch (*p) {
            case '{': return parseObject(out);
            case '[': return parseArray(out);
            case '"': {
                out.type = JValue::Str;
                return parseString(out.str);
            }
            case 't':
                if (end - p >= 4 && !strncmp(p, "true", 4)) {
                    out.type = JValue::Bool; out.boolean = true; p += 4; return true;
                }
                return false;
            case 'f':
                if (end - p >= 5 && !strncmp(p, "false", 5)) {
                    out.type = JValue::Bool; out.boolean = false; p += 5; return true;
                }
                return false;
            case 'n':
                if (end - p >= 4 && !strncmp(p, "null", 4)) {
                    out.type = JValue::Null; p += 4; return true;
                }
                return false;
            default: return parseNumber(out);
        }
    }

    bool parseString(std::string &out) {
        if (*p != '"') return false;
        p++;
        out.clear();
        while (p < end) {
            unsigned char c = (unsigned char)*p;
            if (c == '"') { p++; return true; }
            if (c == '\\') {
                p++;
                if (p >= end) return false;
                switch (*p) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (end - p < 5) return false;
                        unsigned cp = 0;
                        for (int i = 1; i <= 4; i++) {
                            char h = p[i];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                            else return false;
                        }
                        p += 4;
                        // Surrogate pair?
                        if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 7 &&
                            p[1] == '\\' && p[2] == 'u') {
                            unsigned lo = 0;
                            bool ok = true;
                            for (int i = 3; i <= 6; i++) {
                                char h = p[i];
                                lo <<= 4;
                                if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                                else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                                else { ok = false; break; }
                            }
                            if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                p += 6;
                            }
                        }
                        // UTF-8 encode.
                        if (cp < 0x80) out.push_back((char)cp);
                        else if (cp < 0x800) {
                            out.push_back((char)(0xC0 | (cp >> 6)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        } else if (cp < 0x10000) {
                            out.push_back((char)(0xE0 | (cp >> 12)));
                            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back((char)(0xF0 | (cp >> 18)));
                            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
                p++;
            } else if (c < 0x20) {
                return false;  // raw control char inside string
            } else {
                out.push_back((char)c);
                p++;
            }
        }
        return false;  // unterminated
    }

    bool parseNumber(JValue &out) {
        const char *start = p;
        if (p < end && *p == '-') p++;
        while (p < end && isdigit((unsigned char)*p)) p++;
        if (p < end && *p == '.') {
            p++;
            while (p < end && isdigit((unsigned char)*p)) p++;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            p++;
            if (p < end && (*p == '+' || *p == '-')) p++;
            while (p < end && isdigit((unsigned char)*p)) p++;
        }
        if (p == start || (p == start + 1 && *start == '-')) return false;
        out.type = JValue::Num;
        out.number = strtod(std::string(start, (size_t)(p - start)).c_str(), nullptr);
        return true;
    }

    bool parseObject(JValue &out) {
        out.type = JValue::Obj;
        p++;  // '{'
        skipWs();
        if (p < end && *p == '}') { p++; return true; }
        while (p < end) {
            skipWs();
            std::string key;
            if (p >= end || *p != '"' || !parseString(key)) return false;
            skipWs();
            if (p >= end || *p != ':') return false;
            p++;
            JValue v;
            if (!parseValue(v)) return false;
            out.obj.emplace_back(std::move(key), std::move(v));
            skipWs();
            if (p < end && *p == ',') { p++; continue; }
            if (p < end && *p == '}') { p++; return true; }
            return false;
        }
        return false;
    }

    bool parseArray(JValue &out) {
        out.type = JValue::Arr;
        p++;  // '['
        skipWs();
        if (p < end && *p == ']') { p++; return true; }
        while (p < end) {
            JValue v;
            if (!parseValue(v)) return false;
            out.arr.push_back(std::move(v));
            skipWs();
            if (p < end && *p == ',') { p++; continue; }
            if (p < end && *p == ']') { p++; return true; }
            return false;
        }
        return false;
    }
};

}  // namespace

bool jsonParse(const std::string &text, JValue &out) {
    Parser parser{text.data(), text.data() + text.size()};
    if (!parser.parseValue(out)) return false;
    parser.skipWs();
    return parser.p == parser.end;
}

std::string jsonEscape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    return out;
}

}  // namespace vtg
