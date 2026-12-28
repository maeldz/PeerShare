#include "json_value.hpp"

#include <cstdlib>

namespace prospero {

namespace {

constexpr int kMaxDepth = 64;

void AppendUtf8(std::string *out, uint32_t cp) {
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

} // namespace

class JsonParser {
  public:
    explicit JsonParser(const std::string &text) : p_(text.c_str()), end_(text.c_str() + text.size()) {}

    bool ParseDocument(JsonValue *out) {
        if (!ParseValue(out, 0)) return false;
        SkipSpace();
        return p_ == end_;
    }

  private:
    void SkipSpace() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) p_++;
    }

    bool Literal(const char *word) {
        size_t n = std::char_traits<char>::length(word);
        if (static_cast<size_t>(end_ - p_) < n || std::string(p_, n) != word) return false;
        p_ += n;
        return true;
    }

    bool ParseHex4(uint32_t *out) {
        if (end_ - p_ < 4) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            char c = p_[i];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        p_ += 4;
        *out = v;
        return true;
    }

    bool ParseString(std::string *out) {
        if (p_ >= end_ || *p_ != '"') return false;
        p_++;
        while (p_ < end_) {
            char c = *p_++;
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') {
                out->push_back(c);
                continue;
            }
            if (p_ >= end_) return false;
            char e = *p_++;
            switch (e) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    uint32_t cp;
                    if (!ParseHex4(&cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        uint32_t lo;
                        if (end_ - p_ < 2 || p_[0] != '\\' || p_[1] != 'u') return false;
                        p_ += 2;
                        if (!ParseHex4(&lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool ParseNumber(double *out) {
        char *after = nullptr;
        *out = std::strtod(p_, &after);
        if (after == p_ || after > end_) return false;
        p_ = after;
        return true;
    }

    bool ParseValue(JsonValue *out, int depth) {
        if (depth > kMaxDepth) return false;
        SkipSpace();
        if (p_ >= end_) return false;
        char c = *p_;
        if (c == '{') return ParseObject(out, depth);
        if (c == '[') return ParseArray(out, depth);
        if (c == '"') {
            out->type_ = JsonValue::Type::kString;
            return ParseString(&out->str_);
        }
        if (c == 't' || c == 'f') {
            out->type_ = JsonValue::Type::kBool;
            out->bool_ = c == 't';
            return Literal(c == 't' ? "true" : "false");
        }
        if (c == 'n') {
            out->type_ = JsonValue::Type::kNull;
            return Literal("null");
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            out->type_ = JsonValue::Type::kNumber;
            return ParseNumber(&out->num_);
        }
        return false;
    }

    bool ParseArray(JsonValue *out, int depth) {
        out->type_ = JsonValue::Type::kArray;
        p_++;
        SkipSpace();
        if (p_ < end_ && *p_ == ']') {
            p_++;
            return true;
        }
        for (;;) {
            JsonValue item;
            if (!ParseValue(&item, depth + 1)) return false;
            out->items_.push_back(std::move(item));
            SkipSpace();
            if (p_ >= end_) return false;
            if (*p_ == ',') {
                p_++;
                continue;
            }
            if (*p_ == ']') {
                p_++;
                return true;
            }
            return false;
        }
    }

    bool ParseObject(JsonValue *out, int depth) {
        out->type_ = JsonValue::Type::kObject;
        p_++;
        SkipSpace();
        if (p_ < end_ && *p_ == '}') {
            p_++;
            return true;
        }
        for (;;) {
            SkipSpace();
            std::string key;
            if (!ParseString(&key)) return false;
            SkipSpace();
            if (p_ >= end_ || *p_ != ':') return false;
            p_++;
            JsonValue value;
            if (!ParseValue(&value, depth + 1)) return false;
            out->members_.emplace_back(std::move(key), std::move(value));
            SkipSpace();
            if (p_ >= end_) return false;
            if (*p_ == ',') {
                p_++;
                continue;
            }
            if (*p_ == '}') {
                p_++;
                return true;
            }
            return false;
        }
    }

    const char *p_;
    const char *end_;
};

bool JsonValue::Parse(const std::string &text, JsonValue *out) {
    JsonValue value;
    JsonParser parser(text);
    if (!parser.ParseDocument(&value)) return false;
    *out = std::move(value);
    return true;
}

const JsonValue &JsonValue::Get(const std::string &key) const {
    static const JsonValue kNullValue;
    if (type_ != Type::kObject) return kNullValue;
    for (const auto &member : members_) {
        if (member.first == key) return member.second;
    }
    return kNullValue;
}

bool JsonValue::Has(const std::string &key) const { return !Get(key).IsNull(); }

std::string JsonValue::GetString(const std::string &key, const std::string &fallback) const {
    const JsonValue &v = Get(key);
    return v.IsString() ? v.str_ : fallback;
}

long long JsonValue::GetInt(const std::string &key, long long fallback) const {
    const JsonValue &v = Get(key);
    return v.IsNumber() ? static_cast<long long>(v.num_) : fallback;
}

double JsonValue::GetNumber(const std::string &key, double fallback) const {
    const JsonValue &v = Get(key);
    return v.IsNumber() ? v.num_ : fallback;
}

bool JsonValue::GetBool(const std::string &key, bool fallback) const {
    const JsonValue &v = Get(key);
    return v.IsBool() ? v.bool_ : fallback;
}

} // namespace prospero
