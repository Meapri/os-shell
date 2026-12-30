#include "store.hpp"
#include "protocol.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace lumen_id {
namespace {

std::string readWholeFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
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
        if (p >= s.size()) return std::nullopt;
        const size_t start = p;
        if (s[p] == '-' || s[p] == '+') ++p;
        while (p < s.size() && (std::isdigit(static_cast<unsigned char>(s[p])) || s[p] == '.' || s[p] == 'e' || s[p] == 'E' || s[p] == '-' || s[p] == '+')) {
            ++p;
        }
        if (p == start) return std::nullopt;
        const std::string token(s.substr(start, p - start));
        char *end = nullptr;
        const double val = std::strtod(token.c_str(), &end);
        if (!end || end == token.c_str()) return std::nullopt;
        return val;
    }
    void skipValue() {
        skipWs();
        if (p >= s.size()) return;
        const char c = s[p];
        if (c == '"') {
            parseString();
        } else if (c == '{') {
            ++p;
            while (p < s.size() && !consume('}')) {
                parseString();
                consume(':');
                skipValue();
                consume(',');
            }
        } else if (c == '[') {
            ++p;
            while (p < s.size() && !consume(']')) {
                skipValue();
                consume(',');
            }
        } else {
            while (p < s.size() && s[p] != ',' && s[p] != '}' && s[p] != ']' && !std::isspace(static_cast<unsigned char>(s[p]))) {
                ++p;
            }
        }
    }
};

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

    const std::string tmp = path + ".tmp." + std::to_string(::getpid());
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) {
        if (errorOut) *errorOut = std::string("open failed: ") + std::strerror(errno);
        return false;
    }

    size_t written = 0;
    while (written < content.size()) {
        const ssize_t n = ::write(fd, content.data() + written, content.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errorOut) *errorOut = std::string("write failed: ") + std::strerror(errno);
            ::close(fd);
            ::unlink(tmp.c_str());
            return false;
        }
        written += size_t(n);
    }
    ::fchmod(fd, mode);
    ::fsync(fd);
    ::close(fd);

    if (::rename(tmp.c_str(), path.c_str()) < 0) {
        if (errorOut) *errorOut = std::string("rename failed: ") + std::strerror(errno);
        ::unlink(tmp.c_str());
        return false;
    }
    return true;
}

DaemonConfig Store::loadConfig() const {
    DaemonConfig cfg;
    const std::string raw = readWholeFile(configPath());
    if (raw.empty()) return cfg;

    if (auto v = jsonGetBool(raw, "enabled")) cfg.enabled = *v;
    if (auto v = jsonGetBool(raw, "autoDismiss")) cfg.autoDismiss = *v;
    if (auto v = jsonGetString(raw, "devicePath")) cfg.devicePath = *v;
    if (auto v = jsonGetString(raw, "modelDir"); v && !v->empty()) cfg.modelDir = *v;
    if (auto v = jsonGetNumber(raw, "threshold")) cfg.threshold = float(std::clamp(*v, 0.20, 0.90));
    if (auto v = jsonGetNumber(raw, "timeoutMs")) cfg.timeoutMs = std::clamp(int(*v), 1500, 30000);
    if (auto v = jsonGetNumber(raw, "requiredMatches")) cfg.requiredMatches = std::clamp(int(*v), 1, 5);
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
    const std::string raw = readWholeFile(userPath(user));
    if (raw.empty()) return profiles;

    Parser parser{raw, 0};
    if (!parser.consume('{')) return profiles;
    while (parser.p < raw.size() && !parser.consume('}')) {
        auto key = parser.parseString();
        if (!key || !parser.consume(':')) break;
        if (*key != "profiles") {
            parser.skipValue();
            parser.consume(',');
            continue;
        }
        if (!parser.consume('[')) break;
        while (parser.p < raw.size() && !parser.consume(']')) {
            if (!parser.consume('{')) break;
            FaceProfile prof;
            while (parser.p < raw.size() && !parser.consume('}')) {
                auto pk = parser.parseString();
                if (!pk || !parser.consume(':')) break;
                if (*pk == "id") {
                    if (auto v = parser.parseString()) prof.id = *v;
                } else if (*pk == "label") {
                    if (auto v = parser.parseString()) prof.label = *v;
                } else if (*pk == "createdAt") {
                    if (auto v = parser.parseNumber()) prof.createdAt = static_cast<int64_t>(*v);
                } else if (*pk == "embeddings") {
                    if (parser.consume('[')) {
                        while (parser.p < raw.size() && !parser.consume(']')) {
                            if (!parser.consume('[')) break;
                            Embedding emb{};
                            size_t idx = 0;
                            while (parser.p < raw.size() && !parser.consume(']')) {
                                auto num = parser.parseNumber();
                                if (num && idx < emb.size()) emb[idx] = float(*num);
                                ++idx;
                                parser.consume(',');
                            }
                            if (idx == emb.size()) {
                                l2Normalize(emb);
                                prof.embeddings.push_back(emb);
                            }
                            parser.consume(',');
                        }
                    }
                } else {
                    parser.skipValue();
                }
                parser.consume(',');
            }
            if (!prof.id.empty() && !prof.embeddings.empty()) profiles.push_back(std::move(prof));
            parser.consume(',');
        }
        parser.consume(',');
    }
    return profiles;
}

bool Store::saveUserProfiles(const std::string &user, const std::vector<FaceProfile> &profiles,
                             std::string *errorOut) const {
    if (!isValidUsername(user)) {
        if (errorOut) *errorOut = "invalid username";
        return false;
    }

    std::error_code ec;
    const std::string usersDir = dataDir_ + "/users";
    std::filesystem::create_directories(usersDir, ec);
    ::chmod(usersDir.c_str(), 0700);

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
    auto profiles = loadUserProfiles(user);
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
    auto profiles = loadUserProfiles(user);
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
