#include "store.hpp"
#include "protocol.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace lumen_id {
namespace {

constexpr size_t kMaxFileBytes = 4 << 20; // a profile has about 10 KB
constexpr int kMaxDepth = 16;

enum class Reading { Done, Missing, Failed };

// Only a regular file, and not through a link: this runs as root. One that cannot be read is not the same as none.
Reading readWholeFile(const std::string &path, std::string &out) {
    out.clear();
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT ? Reading::Missing : Reading::Failed;
    struct stat info{};
    bool fine = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
    char chunk[16384];
    while (fine) {
        const ssize_t size = ::read(fd, chunk, sizeof(chunk));
        if (size == 0) break;
        if (size < 0 && errno == EINTR) continue;
        fine = size > 0 && out.size() + size_t(size) <= kMaxFileBytes;
        if (fine) out.append(chunk, size_t(size));
    }
    ::close(fd);
    if (!fine) out.clear();
    return fine ? Reading::Done : Reading::Failed;
}

// Simple cursor parser for structured user profile JSON files written by Store::saveUserProfiles.
struct Parser {
    std::string_view s;
    size_t p = 0;

    void skipWs() {
        while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
    }
    bool consume(char c) {
        skipWs();
        if (p < s.size() && s[p] == c) {
            ++p;
            return true;
        }
        return false;
    }
    std::optional<std::string> parseString() {
        skipWs();
        if (p >= s.size() || s[p] != '"') return std::nullopt;
        ++p;
        std::string out;
        bool esc = false;
        while (p < s.size()) {
            const char c = s[p++];
            if (esc) {
                switch (c) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(c); break;
                }
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                return out;
            } else {
                out.push_back(c);
            }
        }
        return std::nullopt;
    }
    std::optional<double> parseNumber() {
        skipWs();
        double value = 0;
        const auto [end, error] = std::from_chars(s.data() + p, s.data() + s.size(), value);
        if (error != std::errc{} || !std::isfinite(value)) return std::nullopt;
        p = size_t(end - s.data());
        return value;
    }
    // Calls `item` for everything up to `close`. False, and for good, as soon as something is not as it should be: a loop
    // that only skipped it would not get any further.
    template <typename Item> bool each(char close, Item item) {
        if (consume(close)) return true;
        do {
            if (!item()) return false;
        } while (consume(','));
        return consume(close);
    }
    // Calls `member` with every key of an object
    template <typename Member> bool eachMember(Member member) {
        return consume('{') && each('}', [&] {
            const auto key = parseString();
            return key && consume(':') && member(*key);
        });
    }
    bool skipValue(int depth = 0) {
        skipWs();
        if (p >= s.size() || depth > kMaxDepth) return false;
        if (s[p] == '"') return parseString().has_value();
        if (s[p] == '{') return eachMember([&](const std::string &) { return skipValue(depth + 1); });
        if (consume('[')) return each(']', [&] { return skipValue(depth + 1); });
        for (const std::string_view word : {"true", "false", "null"}) {
            if (s.substr(p, word.size()) == word) return p += word.size(), true;
        }
        return parseNumber().has_value();
    }
};

bool parseEmbedding(Parser &parser, std::vector<Embedding> &out) {
    Embedding emb{};
    size_t count = 0;
    double square = 0;
    const bool fine = parser.consume('[') && parser.each(']', [&] {
        const auto number = parser.parseNumber();
        if (!number || count == emb.size() || std::fabs(*number) > 1e6) return false;
        emb[count++] = float(*number);
        square += *number * *number;
        return true;
    });
    if (!fine || count != emb.size() || square < 1e-12) return false;
    l2Normalize(emb);
    out.push_back(emb);
    return true;
}

bool parseProfile(Parser &parser, FaceProfile &out) {
    return parser.eachMember([&](const std::string &key) {
        if (key == "id" || key == "label") {
            auto text = parser.parseString();
            if (!text) return false;
            (key == "id" ? out.id : out.label) = std::move(*text);
            return true;
        }
        if (key == "createdAt") {
            const auto number = parser.parseNumber();
            if (!number || std::fabs(*number) > 1e15) return false;
            out.createdAt = static_cast<int64_t>(*number);
            return true;
        }
        if (key == "embeddings") return parser.consume('[') && parser.each(']', [&] { return parseEmbedding(parser, out.embeddings); });
        return parser.skipValue();
    });
}

// All of the file, or nothing of it
bool parseProfiles(std::string_view text, std::vector<FaceProfile> &out) {
    Parser parser{text, 0};
    const bool fine = parser.eachMember([&](const std::string &key) {
        if (key != "profiles") return parser.skipValue();
        return parser.consume('[') && parser.each(']', [&] {
            FaceProfile profile;
            if (!parseProfile(parser, profile)) return false;
            if (!profile.id.empty() && !profile.embeddings.empty()) out.push_back(std::move(profile));
            return true;
        });
    });
    if (!fine) out.clear();
    return fine;
}

// False when there is a file which could not be read: writing a new one would lose what is in it. A damaged one can be
// replaced, and counts as empty.
bool readProfiles(const std::string &path, std::vector<FaceProfile> &out) {
    std::string raw;
    const auto reading = readWholeFile(path, raw);
    if (reading != Reading::Done) return reading == Reading::Missing;
    if (!parseProfiles(raw, out)) std::fprintf(stderr, "lumen-id: %s is damaged: no face in it counts\n", path.c_str());
    return true;
}

} // namespace

Store::Store(std::string dataDir) : dataDir_(std::move(dataDir)) {}

std::string Store::configPath() const {
    return dataDir_ + "/config.json";
}

std::string Store::userPath(const std::string &user) const {
    return dataDir_ + "/users/" + user + ".json";
}

bool Store::writeFileAtomic(const std::string &path, const std::string &content, uint32_t mode, std::string *errorOut) {
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (errorOut) *errorOut = "create_directories failed: " + ec.message();
            return false;
        }
    }

    // A name of its own, so that nobody else writes to it or has put a link there
    std::string tmp = path + ".tmp.XXXXXX";
    const int fd = ::mkostemp(tmp.data(), O_CLOEXEC);
    if (fd < 0) {
        if (errorOut) *errorOut = std::string("open failed: ") + std::strerror(errno);
        return false;
    }
    const auto fail = [&](const char *what) {
        if (errorOut) *errorOut = std::string(what) + " failed: " + std::strerror(errno);
        ::unlink(tmp.c_str());
        return false;
    };

    size_t written = 0;
    bool fine = true;
    while (fine && written < content.size()) {
        const ssize_t n = ::write(fd, content.data() + written, content.size() - written);
        if (n < 0 && errno == EINTR) continue;
        if (n > 0) written += size_t(n);
        else fine = false;
    }
    // Not renamed before it is all there: after a power cut there is the old file or the new one
    fine = fine && ::fchmod(fd, mode) == 0 && ::fsync(fd) == 0;
    const int error = errno;
    if (::close(fd) != 0 && fine) return fail("close");
    if (!fine) {
        errno = error;
        return fail("write");
    }
    if (::rename(tmp.c_str(), path.c_str()) < 0) return fail("rename");

    if (const int directory = ::open(parent.empty() ? "." : parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); directory >= 0) {
        ::fsync(directory);
        ::close(directory);
    }
    return true;
}

DaemonConfig Store::loadConfig() const {
    DaemonConfig cfg;
    std::string raw;
    const auto reading = readWholeFile(configPath(), raw);
    // Perhaps it says that Lumen ID is off
    if (reading == Reading::Failed) cfg.enabled = false;
    if (raw.empty()) return cfg;

    if (auto v = jsonGetBool(raw, "enabled")) cfg.enabled = *v;
    if (auto v = jsonGetBool(raw, "autoDismiss")) cfg.autoDismiss = *v;
    if (auto v = jsonGetString(raw, "devicePath")) cfg.devicePath = *v;
    if (auto v = jsonGetString(raw, "modelDir"); v && !v->empty()) cfg.modelDir = *v;
    if (auto v = jsonGetNumber(raw, "threshold")) cfg.threshold = float(std::clamp(*v, 0.20, 0.90));
    if (auto v = jsonGetNumber(raw, "timeoutMs")) cfg.timeoutMs = int(std::clamp(*v, 1500.0, 30000.0));
    if (auto v = jsonGetNumber(raw, "requiredMatches")) cfg.requiredMatches = int(std::clamp(*v, 1.0, 5.0));
    return cfg;
}

bool Store::saveConfig(const DaemonConfig &config, std::string *errorOut) const {
    std::ostringstream out;
    out << std::fixed << std::setprecision(4);
    out << "{\n"
        << "  \"enabled\": " << (config.enabled ? "true" : "false") << ",\n"
        << "  \"autoDismiss\": " << (config.autoDismiss ? "true" : "false") << ",\n"
        << "  \"devicePath\": " << jsonQuote(config.devicePath) << ",\n"
        << "  \"modelDir\": " << jsonQuote(config.modelDir) << ",\n"
        << "  \"threshold\": " << config.threshold << ",\n"
        << "  \"timeoutMs\": " << config.timeoutMs << ",\n"
        << "  \"requiredMatches\": " << config.requiredMatches << "\n"
        << "}\n";
    return writeFileAtomic(configPath(), out.str(), 0644, errorOut);
}

std::vector<FaceProfile> Store::loadUserProfiles(const std::string &user) const {
    std::vector<FaceProfile> profiles;
    if (!isValidUsername(user)) return profiles;
    readProfiles(userPath(user), profiles);
    return profiles;
}

bool Store::saveUserProfiles(const std::string &user, const std::vector<FaceProfile> &profiles,
                             std::string *errorOut) const {
    if (!isValidUsername(user)) {
        if (errorOut) *errorOut = "invalid username";
        return false;
    }

    const std::string usersDir = dataDir_ + "/users";
    std::error_code ec;
    std::filesystem::create_directories(usersDir, ec);
    if (::chmod(usersDir.c_str(), 0700) != 0) {
        if (errorOut) *errorOut = std::string("chmod failed: ") + std::strerror(errno);
        return false;
    }

    std::ostringstream out;
    out << std::setprecision(7);
    out << "{\"version\":1,\"user\":" << jsonQuote(user) << ",\"profiles\":[\n";
    for (size_t i = 0; i < profiles.size(); ++i) {
        const auto &prof = profiles[i];
        if (i > 0) out << ",\n";
        out << "  {\"id\":" << jsonQuote(prof.id)
            << ",\"label\":" << jsonQuote(prof.label)
            << ",\"createdAt\":" << prof.createdAt
            << ",\"embeddings\":[\n";
        for (size_t e = 0; e < prof.embeddings.size(); ++e) {
            if (e > 0) out << ",\n";
            out << "    [";
            for (size_t k = 0; k < prof.embeddings[e].size(); ++k) {
                if (k > 0) out << ',';
                out << prof.embeddings[e][k];
            }
            out << ']';
        }
        out << "\n  ]}";
    }
    out << "\n]}\n";
    return writeFileAtomic(userPath(user), out.str(), 0600, errorOut);
}

bool Store::addProfile(const std::string &user, const FaceProfile &profile, std::string *errorOut) const {
    std::vector<FaceProfile> profiles;
    if (!isValidUsername(user)) {
        if (errorOut) *errorOut = "invalid username";
        return false;
    }
    if (!readProfiles(userPath(user), profiles)) {
        if (errorOut) *errorOut = "the enrolled faces cannot be read";
        return false;
    }
    profiles.push_back(profile);
    return saveUserProfiles(user, profiles, errorOut);
}

bool Store::deleteProfile(const std::string &user, const std::string &profileId, bool deleteAll,
                          std::string *errorOut) const {
    if (!isValidUsername(user)) {
        if (errorOut) *errorOut = "invalid username";
        return false;
    }
    if (deleteAll) {
        return saveUserProfiles(user, {}, errorOut);
    }
    std::vector<FaceProfile> profiles;
    if (!readProfiles(userPath(user), profiles)) {
        if (errorOut) *errorOut = "the enrolled faces cannot be read";
        return false;
    }
    const size_t before = profiles.size();
    profiles.erase(std::remove_if(profiles.begin(), profiles.end(),
                                  [&](const FaceProfile &p) { return p.id == profileId; }),
                   profiles.end());
    if (profiles.size() == before) {
        if (errorOut) *errorOut = "profile not found";
        return false;
    }
    return saveUserProfiles(user, profiles, errorOut);
}

float Store::bestSimilarity(const std::vector<FaceProfile> &profiles, const Embedding &probe) {
    float best = -1.0f;
    for (const auto &prof : profiles) {
        if (prof.embeddings.empty()) continue;
        Embedding centroid{};
        for (const auto &emb : prof.embeddings) {
            best = std::max(best, cosineSimilarity(emb, probe));
            for (size_t k = 0; k < centroid.size(); ++k) centroid[k] += emb[k];
        }
        if (prof.embeddings.size() > 1) {
            l2Normalize(centroid);
            best = std::max(best, cosineSimilarity(centroid, probe));
        }
    }
    return best;
}

} // namespace lumen_id
