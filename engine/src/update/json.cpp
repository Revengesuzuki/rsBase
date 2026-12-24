// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "update/json.hpp"

#include <cstdint>
#include <cstdlib>

namespace rs::Json {

namespace {

constexpr int MAX_DEPTH = 64;   // an answer nested deeper than this would only be there to overflow the stack

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    bool whole(Value& v) {
        if (!value(v, 0)) return false;
        space();
        return i_ == s_.size();
    }

private:
    void space() { while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r')) ++i_; }
    bool take(char c) { if (i_ < s_.size() && s_[i_] == c) { ++i_; return true; } return false; }
    bool word(std::string_view w) { if (s_.substr(i_, w.size()) != w) return false; i_ += w.size(); return true; }

    bool value(Value& v, int depth) {
        if (depth > MAX_DEPTH) return false;
        space();
        if (i_ >= s_.size()) return false;
        switch (s_[i_]) {
            case '{': return object(v, depth);
            case '[': return array(v, depth);
            case '"': v.kind = Value::String; return string(v.text);
            case 't': v.kind = Value::Bool; v.truth = true; return word("true");
            case 'f': v.kind = Value::Bool; return word("false");
            case 'n': return word("null");
            default:  v.kind = Value::Number; return number(v.number);
        }
    }

    bool object(Value& v, int depth) {
        v.kind = Value::Object;
        ++i_;
        space();
        if (take('}')) return true;
        while (true) {
            std::string key;
            space();
            if (i_ >= s_.size() || s_[i_] != '"' || !string(key)) return false;
            space();
            if (!take(':')) return false;
            Value x;
            if (!value(x, depth + 1)) return false;
            v.fields[key] = std::move(x);
            space();
            if (take('}')) return true;
            if (!take(',')) return false;
        }
    }

    bool array(Value& v, int depth) {
        v.kind = Value::Array;
        ++i_;
        space();
        if (take(']')) return true;
        while (true) {
            v.items.emplace_back();
            if (!value(v.items.back(), depth + 1)) return false;
            space();
            if (take(']')) return true;
            if (!take(',')) return false;
        }
    }

    bool digits() {
        const size_t a = i_;
        while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
        return i_ > a;
    }

    bool number(double& x) {
        const size_t a = i_;
        take('-');
        if (!take('0') && !digits()) return false;
        if (take('.') && !digits()) return false;
        if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
            ++i_;
            if (!take('+')) take('-');
            if (!digits()) return false;
        }
        x = std::strtod(std::string(s_.substr(a, i_ - a)).c_str(), nullptr);
        return true;
    }

    bool hex4(uint32_t& c) {
        if (i_ + 4 > s_.size()) return false;
        c = 0;
        for (int k = 0; k < 4; ++k) {
            const char h = s_[i_++];
            const int d = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
            if (d < 0) return false;
            c = c * 16 + uint32_t(d);
        }
        return true;
    }

    static void utf8(std::string& out, uint32_t c) {
        if (c < 0x80) { out += char(c); return; }
        if (c < 0x800) out += char(0xC0 | c >> 6);
        else {
            if (c < 0x10000) out += char(0xE0 | c >> 12);
            else { out += char(0xF0 | c >> 18); out += char(0x80 | (c >> 12 & 0x3F)); }
            out += char(0x80 | (c >> 6 & 0x3F));
        }
        out += char(0x80 | (c & 0x3F));
    }

    bool string(std::string& out) {
        ++i_;
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') { out += c; continue; }
            if (i_ >= s_.size()) return false;
            switch (s_[i_++]) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t a = 0, b = 0;
                    if (!hex4(a)) return false;
                    if (a >= 0xD800 && a < 0xDC00) {   // the first half of a character outside the basic plane
                        const size_t back = i_;
                        if (word("\\u") && hex4(b) && b >= 0xDC00 && b < 0xE000) a = 0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00);
                        else { a = 0xFFFD; i_ = back; }
                    } else if (a >= 0xDC00 && a < 0xE000) a = 0xFFFD;
                    utf8(out, a);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    std::string_view s_;
    size_t i_ = 0;
};

} // namespace

const Value& Value::operator[](const std::string& key) const {
    static const Value none;
    const auto it = fields.find(key);
    return it == fields.end() ? none : it->second;
}

std::optional<Value> parse(std::string_view text) {
    Value v;
    if (!Parser(text).whole(v)) return std::nullopt;
    return v;
}

} // namespace rs::Json
