#pragma once
// Minimal JSON document for reading third-party API answers. Parsing is strict enough to reject
// truncated bodies; numbers are kept as doubles, which covers every field the debrid APIs use.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace prospero {

class JsonValue {
  public:
    enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };

    static bool Parse(const std::string &text, JsonValue *out);

    Type type() const { return type_; }
    bool IsNull() const { return type_ == Type::kNull; }
    bool IsObject() const { return type_ == Type::kObject; }
    bool IsArray() const { return type_ == Type::kArray; }
    bool IsString() const { return type_ == Type::kString; }
    bool IsNumber() const { return type_ == Type::kNumber; }
    bool IsBool() const { return type_ == Type::kBool; }

    // Missing keys and wrong types return the fallback, so callers can read optional fields directly.
    const JsonValue &Get(const std::string &key) const;
    bool Has(const std::string &key) const;
    std::string GetString(const std::string &key, const std::string &fallback = "") const;
    long long GetInt(const std::string &key, long long fallback = 0) const;
    double GetNumber(const std::string &key, double fallback = 0) const;
    bool GetBool(const std::string &key, bool fallback = false) const;

    const std::vector<JsonValue> &items() const { return items_; }
    const std::vector<std::pair<std::string, JsonValue>> &members() const { return members_; }

    const std::string &str() const { return str_; }
    double num() const { return num_; }
    bool boolean() const { return bool_; }

  private:
    friend class JsonParser;

    Type type_ = Type::kNull;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::vector<JsonValue> items_;
    std::vector<std::pair<std::string, JsonValue>> members_;
};

} // namespace prospero
