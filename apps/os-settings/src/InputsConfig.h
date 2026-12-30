// The settings of ~/.config/hypr/config/inputs.lua this app can change.
//
// The file belongs to the user: it holds curves and comments next to the values. So only the value
// itself is replaced, and only when its key stands on exactly one line of the file. Everything else
// stays byte for byte.
#pragma once

#include <optional>
#include <string>
#include <string_view>

enum class InputKey { PointerSpeed, ScrollSpeed, TapAndDrag, Drag3fg, RepeatDelay, RepeatRate };

struct InputsConfig {
    std::optional<double> pointerSpeed, scrollSpeed;
    std::optional<bool> tapAndDrag, drag3fg;
    std::optional<int> repeatDelay, repeatRate;

    bool operator==(const InputsConfig &) const = default;
    // A key that is missing, commented out, set twice or not a plain value stays empty
    static InputsConfig parse(std::string_view source);
};

// The source with one value replaced; nothing when the key cannot be found for certain or `value` is
// not what the key takes.
std::optional<std::string> patchInputs(std::string_view source, InputKey key, std::string_view value);

enum class InputsWrite { Unchanged, Written, NoFile, KeyNotFound, WriteFailed };
// Reads the file again before it changes it, and replaces it in one step. A symlink stays one.
InputsWrite writeInput(const std::string &path, InputKey key, std::string_view value);

std::string inputsConfigPath(); // in $XDG_CONFIG_HOME or ~/.config
