#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lumen_id {

inline constexpr const char *kDefaultSocketPath = "/run/lumen-id/lumen-id.sock";
inline constexpr const char *kDefaultDataDir = "/var/lib/lumen-id";
inline constexpr const char *kDefaultModelDir = "/usr/share/lumen-id/models";

// Minimal JSON string escaping & field extraction helpers (zero external deps, safe for PAM module).
std::string jsonEscape(std::string_view text);
std::string jsonQuote(std::string_view text);

std::string base64Encode(const std::vector<uint8_t> &bytes);

// Extracts top-level string/bool/number fields from a flat JSON object line.
std::optional<std::string> jsonGetString(std::string_view json, std::string_view key);
std::optional<bool> jsonGetBool(std::string_view json, std::string_view key);
std::optional<double> jsonGetNumber(std::string_view json, std::string_view key);

// Connects to UNIX stream socket with timeout. Returns fd >= 0 on success, -1 on failure.
int connectUnixSocket(const std::string &socketPath, int timeoutMs);

// Whether whoever listens at the other end is root, or this process's own user (tests). Nobody else may say who somebody is.
bool isPeerTrusted(int fd);

// Writes a newline-terminated JSON line, within `timeoutMs` for all of it. Returns false on error.
bool writeJsonLine(int fd, std::string_view line, int timeoutMs = 2000);

// Reads a single newline-terminated line up to maxBytes with poll timeout.
// Returns std::nullopt on EOF, timeout, or error.
std::optional<std::string> readJsonLine(int fd, std::string &buffer, int timeoutMs, size_t maxBytes = 65536);

// Validates UNIX username characters (alphanumeric, '-', '_', '.'; rejects '/', "..", empty).
bool isValidUsername(std::string_view user);

} // namespace lumen_id
