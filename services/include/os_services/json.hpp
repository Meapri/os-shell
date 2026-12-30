// Small JSON value. Object keys keep their order and unknown keys survive a round trip, which the
// shared preference files rely on.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace os_services {

class Json {
public:
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : value_(v) {}
    Json(int v) : value_(int64_t(v)) {}
    Json(int64_t v) : value_(v) {}
    Json(double v) : value_(v) {}
    Json(const char* v) : value_(std::string(v)) {}
    Json(std::string v) : value_(std::move(v)) {}
    Json(std::string_view v) : value_(std::string(v)) {}
    Json(Array v) : value_(std::move(v)) {}
    Json(Object v) : value_(std::move(v)) {}

    static Json array() { return Json(Array{}); }
    static Json object() { return Json(Object{}); }
    // Nothing on malformed input, including trailing garbage
    static std::optional<Json> parse(std::string_view text);
    std::string dump() const;

    bool isNull() const { return std::holds_alternative<std::monostate>(value_); }
    bool isBool() const { return std::holds_alternative<bool>(value_); }
    bool isNumber() const { return std::holds_alternative<int64_t>(value_) || std::holds_alternative<double>(value_); }
    bool isString() const { return std::holds_alternative<std::string>(value_); }
    bool isArray() const { return std::holds_alternative<Array>(value_); }
    bool isObject() const { return std::holds_alternative<Object>(value_); }

    // The value, or the fallback when it has another type
    bool boolean(bool fallback = false) const;
    int64_t integer(int64_t fallback = 0) const;
    double number(double fallback = 0) const;
    std::string string(std::string fallback = {}) const;

    // Empty for anything that is not an array / object
    const Array& items() const;
    const Object& members() const;

    // Null for a missing key
    const Json& operator[](std::string_view key) const;
    bool contains(std::string_view key) const;
    // Turns a non-object into an object first
    Json& set(std::string_view key, Json value);
    void erase(std::string_view key);
    void push(Json value);

    bool operator==(const Json&) const = default;

private:
    std::variant<std::monostate, bool, int64_t, double, std::string, Array, Object> value_;
};

} // namespace os_services
