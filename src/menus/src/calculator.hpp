#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace os_shell::menus {

// The result of an expression typed into the launcher, "1280 * 1.5" -> "1920", or nullopt when the text is
// not arithmetic. A lone number counts only after a leading "=".
//
// + - * / ^ and parentheses, with × x ÷ as aliases and commas in numbers ignored. "15%" is 0.15, and
// "17 % 5" the remainder.
std::optional<std::string> calculate(std::string_view text);

} // namespace os_shell::menus
