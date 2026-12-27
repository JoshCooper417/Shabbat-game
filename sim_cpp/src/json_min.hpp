#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace shabbat {

// Minimal zero-dependency JSON DOM for parsing ts_parity_golden.json,
// RuleSet JSON configs, and serializing telemetry JSON.
struct JsonValue {
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool bval = false;
    double nval = 0.0;
    std::string sval;
    std::vector<JsonValue> aval;
    std::map<std::string, JsonValue> oval;

    bool is_null() const noexcept { return type == Type::Null; }
    bool is_bool() const noexcept { return type == Type::Bool; }
    bool is_number() const noexcept { return type == Type::Number; }
    bool is_string() const noexcept { return type == Type::String; }
    bool is_array() const noexcept { return type == Type::Array; }
    bool is_object() const noexcept { return type == Type::Object; }

    int64_t as_i64() const {
        if (type != Type::Number) throw std::runtime_error("JSON: expected number");
        return static_cast<int64_t>(nval);
    }
    int64_t as_strict_i64() const {
        if (type != Type::Number || !std::isfinite(nval) || std::floor(nval) != nval) {
            throw std::runtime_error("JSON: expected integer");
        }
        return static_cast<int64_t>(nval);
    }
    int as_int() const { return static_cast<int>(as_i64()); }
    double as_double() const {
        if (type != Type::Number) throw std::runtime_error("JSON: expected number");
        return nval;
    }
    bool as_bool() const {
        if (type != Type::Bool) throw std::runtime_error("JSON: expected bool");
        return bval;
    }
    const std::string& as_string() const {
        if (type != Type::String) throw std::runtime_error("JSON: expected string");
        return sval;
    }
    const std::vector<JsonValue>& as_array() const {
        if (type != Type::Array) throw std::runtime_error("JSON: expected array");
        return aval;
    }
    const std::map<std::string, JsonValue>& as_object() const {
        if (type != Type::Object) throw std::runtime_error("JSON: expected object");
        return oval;
    }

    bool has(const std::string& key) const {
        return type == Type::Object && oval.find(key) != oval.end();
    }

    const JsonValue& at(const std::string& key) const {
        if (type != Type::Object) throw std::runtime_error("JSON: expected object for key " + key);
        auto it = oval.find(key);
        if (it == oval.end()) throw std::runtime_error("JSON: missing key " + key);
        return it->second;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : s_(src), pos_(0) {}

    JsonValue parse() {
        skip_ws();
        JsonValue v = parse_value();
        skip_ws();
        if (pos_ != s_.size()) {
            throw std::runtime_error("JSON: trailing data after root value");
        }
        return v;
    }

private:
    std::string_view s_;
    size_t pos_;

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
            ++pos_;
        }
    }

    char peek() const {
        return pos_ < s_.size() ? s_[pos_] : '\0';
    }

    char get() {
        if (pos_ >= s_.size()) throw std::runtime_error("JSON: unexpected EOF");
        return s_[pos_++];
    }

    JsonValue parse_value() {
        skip_ws();
        char c = peek();
        if (c == '{') return parse_object();
        if (c == '[') return parse_array();
        if (c == '"') {
            JsonValue v;
            v.type = JsonValue::Type::String;
            v.sval = parse_string();
            return v;
        }
        if (c == 't') {
            expect("true");
            JsonValue v;
            v.type = JsonValue::Type::Bool;
            v.bval = true;
            return v;
        }
        if (c == 'f') {
            expect("false");
            JsonValue v;
            v.type = JsonValue::Type::Bool;
            v.bval = false;
            return v;
        }
        if (c == 'n') {
            expect("null");
            return JsonValue{};
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number();
        }
        throw std::runtime_error(std::string("JSON: unexpected char '") + c + "' at pos " + std::to_string(pos_));
    }

    void expect(std::string_view lit) {
        if (s_.substr(pos_, lit.size()) != lit) {
            throw std::runtime_error("JSON: expected literal " + std::string(lit));
        }
        pos_ += lit.size();
    }

    std::string parse_string() {
        if (get() != '"') throw std::runtime_error("JSON: expected '\"'");
        std::string out;
        while (pos_ < s_.size()) {
            char c = get();
            if (c == '"') return out;
            if (c == '\\') {
                char e = get();
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) throw std::runtime_error("JSON: short \\u escape");
                        uint32_t cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<uint32_t>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<uint32_t>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<uint32_t>(h - 'A' + 10);
                            else throw std::runtime_error("JSON: invalid hex in \\u");
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        out.push_back(e);
                        break;
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("JSON: unterminated string");
    }

    JsonValue parse_number() {
        size_t start = pos_;
        if (peek() == '-') ++pos_;
        while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        std::string tmp(s_.substr(start, pos_ - start));
        JsonValue v;
        v.type = JsonValue::Type::Number;
        v.nval = std::strtod(tmp.c_str(), nullptr);
        return v;
    }

    JsonValue parse_array() {
        get();  // '['
        JsonValue v;
        v.type = JsonValue::Type::Array;
        skip_ws();
        if (peek() == ']') {
            get();
            return v;
        }
        while (true) {
            skip_ws();
            v.aval.push_back(parse_value());
            skip_ws();
            char c = get();
            if (c == ']') break;
            if (c != ',') throw std::runtime_error("JSON: expected ',' or ']' in array");
        }
        return v;
    }

    JsonValue parse_object() {
        get();  // '{'
        JsonValue v;
        v.type = JsonValue::Type::Object;
        skip_ws();
        if (peek() == '}') {
            get();
            return v;
        }
        while (true) {
            skip_ws();
            std::string key = parse_string();
            skip_ws();
            if (get() != ':') throw std::runtime_error("JSON: expected ':' in object");
            skip_ws();
            v.oval.emplace(std::move(key), parse_value());
            skip_ws();
            char c = get();
            if (c == '}') break;
            if (c != ',') throw std::runtime_error("JSON: expected ',' or '}' in object");
        }
        return v;
    }
};

inline JsonValue parse_json(std::string_view s) {
    return JsonParser(s).parse();
}

inline std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace shabbat
