// Minimal JSON reader shared by the source resolvers (Windows and Android).
// Only what the resolvers need: parse a service reply, read a few fields, and
// quote a string for the single-line reply. No generic serializer.
#pragma once

#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<Value> items;                          // array
    std::vector<std::pair<std::string, Value>> fields; // object, insertion order

    bool isNull() const { return type == Type::Null; }
    bool isArray() const { return type == Type::Array; }
    bool isObject() const { return type == Type::Object; }

    // Object member lookup; null when absent or when this is not an object.
    const Value* find(const char* key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& field : fields)
            if (field.first == key) return &field.second;
        return nullptr;
    }
    // Member lookup that also treats an explicit JSON null as absent, matching
    // how the .NET resolver tested "is this field present".
    const Value* value(const char* key) const {
        const Value* child = find(key);
        return child && !child->isNull() ? child : nullptr;
    }
    const Value* at(std::size_t index) const {
        return type == Type::Array && index < items.size() ? &items[index] : nullptr;
    }
    // Convenience accessors treat a missing or mistyped value as empty / 0.
    std::string str(const char* key = nullptr) const {
        if (key) {
            const Value* child = find(key);
            return child ? child->str() : std::string();
        }
        switch (type) {
        case Type::String: return text;
        case Type::Number: return numberText();
        case Type::Bool: return boolean ? "true" : "false";
        default: return std::string();
        }
    }
    double num() const { return type == Type::Number ? number : 0.0; }

private:
    // Matches how the .NET resolver prints a JSON number: integral values have
    // no decimal point, so "200" and "-110" compare equal to the service codes.
    std::string numberText() const {
        if (!std::isfinite(number)) return std::string();
        if (number == std::floor(number) && std::fabs(number) < 1e15) {
            char buffer[32];
            std::snprintf(buffer, sizeof buffer, "%.0f", number);
            return buffer;
        }
        char buffer[64];
        std::snprintf(buffer, sizeof buffer, "%g", number);
        return buffer;
    }
};

class ParseError : public std::runtime_error {
public:
    explicit ParseError(const char* what) : std::runtime_error(what) {}
};

namespace detail {

inline void appendUtf8(std::string& out, unsigned code) {
    if (code < 0x80) {
        out += char(code);
    } else if (code < 0x800) {
        out += char(0xC0 | (code >> 6));
        out += char(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += char(0xE0 | (code >> 12));
        out += char(0x80 | ((code >> 6) & 0x3F));
        out += char(0x80 | (code & 0x3F));
    } else {
        out += char(0xF0 | (code >> 18));
        out += char(0x80 | ((code >> 12) & 0x3F));
        out += char(0x80 | ((code >> 6) & 0x3F));
        out += char(0x80 | (code & 0x3F));
    }
}

class Reader {
public:
    Reader(const char* data, std::size_t size) : p(data), end(data + size) {}

    Value document() {
        Value value = parse(0);
        skipSpace();
        if (p != end) fail("trailing characters");
        return value;
    }

private:
    const char* p;
    const char* end;

    [[noreturn]] void fail(const char* why) { throw ParseError(why); }
    void skipSpace() {
        while (p != end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }
    bool consume(char c) {
        skipSpace();
        if (p == end || *p != c) return false;
        ++p;
        return true;
    }
    void expect(char c) {
        if (!consume(c)) fail("unexpected token");
    }
    Value parse(int depth) {
        if (depth > 64) fail("nesting too deep");
        skipSpace();
        if (p == end) fail("unexpected end");
        switch (*p) {
        case '{': return parseObject(depth);
        case '[': return parseArray(depth);
        case '"': return parseString();
        case 't':
            literal("true", 4);
            return makeBool(true);
        case 'f':
            literal("false", 5);
            return makeBool(false);
        case 'n':
            literal("null", 4);
            return Value();
        default: return parseNumber();
        }
    }
    static Value makeBool(bool b) {
        Value v;
        v.type = Type::Bool;
        v.boolean = b;
        return v;
    }
    void literal(const char* text, std::size_t size) {
        if (std::size_t(end - p) < size || std::string(p, p + size) != text) fail("bad literal");
        p += size;
    }
    Value parseObject(int depth) {
        Value value;
        value.type = Type::Object;
        expect('{');
        if (consume('}')) return value;
        for (;;) {
            skipSpace();
            if (p == end || *p != '"') fail("object key expected");
            Value key = parseString();
            expect(':');
            value.fields.emplace_back(key.text, parse(depth + 1));
            skipSpace();
            if (consume(',')) continue;
            expect('}');
            return value;
        }
    }
    Value parseArray(int depth) {
        Value value;
        value.type = Type::Array;
        expect('[');
        if (consume(']')) return value;
        for (;;) {
            value.items.push_back(parse(depth + 1));
            skipSpace();
            if (consume(',')) continue;
            expect(']');
            return value;
        }
    }
    unsigned hex4() {
        if (end - p < 4) fail("short escape");
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            char c = *p++;
            value <<= 4;
            if (c >= '0' && c <= '9') value |= unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') value |= unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= unsigned(c - 'A' + 10);
            else fail("bad escape");
        }
        return value;
    }
    Value parseString() {
        Value value;
        value.type = Type::String;
        expect('"');
        for (;;) {
            if (p == end) fail("unterminated string");
            char c = *p++;
            if (c == '"') break;
            if (c != '\\') { value.text += c; continue; }
            if (p == end) fail("unterminated escape");
            switch (*p++) {
            case '"': value.text += '"'; break;
            case '\\': value.text += '\\'; break;
            case '/': value.text += '/'; break;
            case 'b': value.text += '\b'; break;
            case 'f': value.text += '\f'; break;
            case 'n': value.text += '\n'; break;
            case 'r': value.text += '\r'; break;
            case 't': value.text += '\t'; break;
            case 'u': {
                unsigned code = hex4();
                if (code >= 0xD800 && code <= 0xDBFF && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    unsigned low = hex4();
                    if (low >= 0xDC00 && low <= 0xDFFF)
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    else
                        fail("bad surrogate pair");
                }
                appendUtf8(value.text, code);
                break;
            }
            default: fail("bad escape");
            }
        }
        return value;
    }
    Value parseNumber() {
        const char* start = p;
        if (p != end && (*p == '-' || *p == '+')) ++p;
        bool digits = false;
        while (p != end && *p >= '0' && *p <= '9') { ++p; digits = true; }
        if (p != end && *p == '.') {
            ++p;
            while (p != end && *p >= '0' && *p <= '9') { ++p; digits = true; }
        }
        if (!digits) fail("bad number");
        if (p != end && (*p == 'e' || *p == 'E')) {
            ++p;
            if (p != end && (*p == '-' || *p == '+')) ++p;
            while (p != end && *p >= '0' && *p <= '9') ++p;
        }
        Value value;
        value.type = Type::Number;
        value.number = std::strtod(std::string(start, p).c_str(), nullptr);
        return value;
    }
};

} // namespace detail

inline Value parse(const std::string& text) {
    return detail::Reader(text.data(), text.size()).document();
}

// Escapes a UTF-8 string for a JSON string literal (no surrounding quotes added
// by the caller; this returns the quotes too).
inline std::string quote(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 2);
    out += '"';
    for (unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        // The .NET helper used JavaScriptSerializer, which escapes these four
        // for HTML safety. Matching it keeps the two resolvers byte identical.
        case '<': out += "\\u003c"; break;
        case '>': out += "\\u003e"; break;
        case '&': out += "\\u0026"; break;
        case '\'': out += "\\u0027"; break;
        default:
            if (c < 0x20) {
                static const char* digits = "0123456789abcdef";
                out += "\\u00";
                out += digits[c >> 4];
                out += digits[c & 0xF];
            } else {
                out += char(c);
            }
        }
    }
    out += '"';
    return out;
}

} // namespace json
