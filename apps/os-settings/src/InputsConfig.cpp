#include "InputsConfig.h"
#include "os_services/paths.hpp"
#include <charconv>
#include <filesystem>

namespace {
enum class Kind { Number, Integer, Boolean };

struct Spec {
    std::string_view name;
    bool local; // "local NAME = …" at the start of a line; otherwise a table field
    Kind kind;
};

Spec specOf(InputKey key) {
    switch (key) {
        case InputKey::PointerSpeed: return {"POINTER_SPEED", true, Kind::Number};
        case InputKey::ScrollSpeed: return {"SCROLL_SPEED", true, Kind::Number};
        case InputKey::TapAndDrag: return {"tap_and_drag", false, Kind::Boolean};
        case InputKey::Drag3fg: return {"drag_3fg", false, Kind::Integer};
        case InputKey::RepeatDelay: return {"repeat_delay", false, Kind::Integer};
        case InputKey::RepeatRate: return {"repeat_rate", false, Kind::Integer};
    }
    return {};
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// The length of the literal `text` starts with, 0 when it is anything else (an expression, a name)
size_t literalLength(std::string_view text, Kind kind) {
    size_t end = 0;
    if (kind == Kind::Boolean) {
        end = text.starts_with("true") ? 4 : text.starts_with("false") ? 5 : 0;
    } else {
        while (end < text.size() && isDigit(text[end])) ++end;
        if (kind == Kind::Number && end > 0 && end + 1 < text.size() && text[end] == '.' && isDigit(text[end + 1])) {
            ++end;
            while (end < text.size() && isDigit(text[end])) ++end;
        }
    }
    if (end == 0) return 0;
    // Only a comma, a comment or the end of the line may follow. "250 * 2" is not a plain value.
    size_t next = end;
    while (next < text.size() && (text[next] == ' ' || text[next] == '\t' || text[next] == '\r')) ++next;
    const std::string_view rest = text.substr(next);
    return rest.empty() || rest[0] == ',' || rest[0] == ';' || rest[0] == '}' || rest.starts_with("--") ? end : 0;
}

struct Range {
    size_t begin, length;
};

std::optional<Range> find(std::string_view source, const Spec &spec) {
    std::optional<Range> found;
    for (size_t start = 0; start < source.size();) {
        const size_t newline = std::min(source.find('\n', start), source.size());
        const std::string_view line = source.substr(start, newline - start);
        size_t at = 0;
        const auto blanks = [&] {
            const size_t from = at;
            while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) ++at;
            return at > from;
        };
        bool matches = true;
        if (spec.local) {
            matches = line.starts_with("local");
            at = matches ? 5 : 0;
            matches = matches && blanks();
        } else {
            blanks();
        }
        if (matches && line.substr(at).starts_with(spec.name)) {
            at += spec.name.size();
            blanks();
            if (at < line.size() && line[at] == '=' && !line.substr(at).starts_with("==")) {
                ++at;
                blanks();
                const size_t length = literalLength(line.substr(at), spec.kind);
                // Set twice, or to something else: which one counts is not ours to guess
                if (length == 0 || found) return {};
                found = Range{start + at, length};
            }
        }
        start = newline + 1;
    }
    return found;
}

template <typename T> std::optional<T> number(std::string_view source, InputKey key) {
    const auto range = find(source, specOf(key));
    if (!range) return {};
    const std::string_view text = source.substr(range->begin, range->length);
    T value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} ? std::optional(value) : std::nullopt;
}
} // namespace

InputsConfig InputsConfig::parse(std::string_view source) {
    InputsConfig config;
    config.pointerSpeed = number<double>(source, InputKey::PointerSpeed);
    config.scrollSpeed = number<double>(source, InputKey::ScrollSpeed);
    config.repeatDelay = number<int>(source, InputKey::RepeatDelay);
    config.repeatRate = number<int>(source, InputKey::RepeatRate);
    if (const auto fingers = number<int>(source, InputKey::Drag3fg)) config.drag3fg = *fingers == 1;
    if (const auto range = find(source, specOf(InputKey::TapAndDrag))) config.tapAndDrag = source[range->begin] == 't';
    return config;
}

std::optional<std::string> patchInputs(std::string_view source, InputKey key, std::string_view value) {
    const Spec spec = specOf(key);
    const auto range = find(source, spec);
    if (!range || value.empty() || literalLength(value, spec.kind) != value.size()) return {};
    std::string result(source);
    result.replace(range->begin, range->length, value);
    return result;
}

InputsWrite writeInput(const std::string &path, InputKey key, std::string_view value) {
    std::error_code error;
    const auto real = std::filesystem::canonical(path, error);
    const auto source = error ? std::nullopt : os_services::readFile(real);
    if (!source) return InputsWrite::NoFile;
    const auto patched = patchInputs(*source, key, value);
    if (!patched) return InputsWrite::KeyNotFound;
    if (*patched == *source) return InputsWrite::Unchanged;
    return os_services::writeFileAtomic(real, *patched) ? InputsWrite::Written : InputsWrite::WriteFailed;
}

std::string inputsConfigPath() {
    return os_services::paths::configDir() + "/hypr/config/inputs.lua";
}
