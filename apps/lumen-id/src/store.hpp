#pragma once

#include "face_engine.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace lumen_id {

struct DaemonConfig {
    bool enabled = true;
    bool autoDismiss = true; // true: unlock immediately on match; false: wait for key/click to dismiss
    std::string devicePath; // empty = auto-discover IR camera
    std::string modelDir = "/usr/share/lumen-id/models";
    float threshold = 0.42f;
    int timeoutMs = 6000;
    int requiredMatches = 2;
};

struct FaceProfile {
    std::string id;
    std::string label;
    int64_t createdAt = 0; // UNIX epoch seconds
    std::vector<Embedding> embeddings;
};

class Store {
public:
    explicit Store(std::string dataDir = "/var/lib/lumen-id");

    const std::string &dataDir() const { return dataDir_; }

    DaemonConfig loadConfig() const;
    bool saveConfig(const DaemonConfig &config, std::string *errorOut = nullptr) const;

    std::vector<FaceProfile> loadUserProfiles(const std::string &user) const;
    bool saveUserProfiles(const std::string &user, const std::vector<FaceProfile> &profiles,
                          std::string *errorOut = nullptr) const;

    bool addProfile(const std::string &user, const FaceProfile &profile, std::string *errorOut = nullptr) const;
    bool deleteProfile(const std::string &user, const std::string &profileId, bool deleteAll,
                       std::string *errorOut = nullptr) const;

    // Evaluates best cosine similarity of `probe` against all stored embeddings for `user`.
    static float bestSimilarity(const std::vector<FaceProfile> &profiles, const Embedding &probe);

private:
    std::string configPath() const;
    std::string userPath(const std::string &user) const;
    static bool writeFileAtomic(const std::string &path, const std::string &content, uint32_t mode,
                                std::string *errorOut);

    std::string dataDir_;
};

} // namespace lumen_id
