#include "os_services/paths.hpp"

#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>

namespace os_services {

std::string envOr(const char* name, std::string_view fallback) {
    const char* value = std::getenv(name);
    return value && *value ? std::string(value) : std::string(fallback);
}

namespace paths {

std::string home() {
    if (std::string value = envOr("HOME", ""); !value.empty()) return value;
    const passwd* user = getpwuid(getuid());
    return user ? user->pw_dir : "/";
}

std::string runtimeDir() { return envOr("XDG_RUNTIME_DIR", "/run/user/" + std::to_string(getuid())); }
std::string stateDir() { return envOr("XDG_STATE_HOME", home() + "/.local/state"); }
std::string configDir() { return envOr("XDG_CONFIG_HOME", home() + "/.config"); }
std::string localBin() { return home() + "/.local/bin"; }

std::vector<std::string> dataDirs() {
    std::vector<std::string> dirs{envOr("XDG_DATA_HOME", home() + "/.local/share")};
    for (std::string& dir : split(envOr("XDG_DATA_DIRS", "/usr/local/share:/usr/share"), ':')) {
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        if (!dir.empty() && std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) dirs.push_back(std::move(dir));
    }
    return dirs;
}

} // namespace paths

std::optional<std::string> readFile(const std::string& path) {
    // Apps name files too, as the picture of a notification: a pipe would keep the shell waiting, and a device such as
    // /dev/zero never ends
    constexpr size_t kMost = 64u << 20;
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat info{};
    std::string out;
    char buffer[16384];
    ssize_t n = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) ? 1 : -1;
    if (n > 0 && info.st_size > 0 && size_t(info.st_size) <= kMost) {
        out.reserve(size_t(info.st_size));
    }
    while (n > 0) {
        n = read(fd, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) n = 1;
        else if (n > 0) out.append(buffer, size_t(n));
        if (out.size() > kMost) n = -1;
    }
    close(fd);
    if (n < 0) return {};
    return out;
}

bool writeFileAtomic(const std::string& path, std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::string temporary = path + ".XXXXXX";
    const int fd = mkostemp(temporary.data(), O_CLOEXEC);
    if (fd < 0) return false;
    struct stat old{};
    fchmod(fd, stat(path.c_str(), &old) == 0 ? old.st_mode & 0777 : 0644);
    bool ok = true;
    while (ok && !content.empty()) {
        const ssize_t n = write(fd, content.data(), content.size());
        if (n < 0 && errno == EINTR) continue;
        ok = n > 0;
        if (ok) content.remove_prefix(size_t(n));
    }
    ok = close(fd) == 0 && ok;
    ok = ok && rename(temporary.c_str(), path.c_str()) == 0;
    if (!ok) unlink(temporary.c_str());
    return ok;
}

bool fileExists(const std::string& path) {
    return access(path.c_str(), F_OK) == 0;
}

std::string_view trim(std::string_view text) {
    constexpr std::string_view kSpace = " \t\r\n\f\v";
    const size_t first = text.find_first_not_of(kSpace);
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> out;
    while (true) {
        const size_t at = text.find(separator);
        out.emplace_back(text.substr(0, at));
        if (at == text.npos) return out;
        text.remove_prefix(at + 1);
    }
}

std::string toLowerAscii(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return out;
}

} // namespace os_services
