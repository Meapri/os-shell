// One enrollment or recognition test of Lumen ID, as `lumen-id --json` tells it line by line. No window and no
// process here: what comes in is text, what comes out is what the sheet shows.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct LumenIdProfile {
    std::string id, label;
    int64_t createdAt = 0; // seconds since 1970
    int samples = 0;
    bool operator==(const LumenIdProfile &) const = default;

    std::string summary() const; // "2026년 12월 30일 등록 · 얼굴 샘플 5개"
};
// "기본 얼굴" for the first, then the first free "추가 얼굴 N"
std::string nextLumenIdLabel(const std::vector<LumenIdProfile> &profiles);

struct LumenIdScan {
    enum class Kind { Enroll, Test };
    enum class Phase { Closed, Authorizing, Scanning, Done, Failed };

    struct Face {
        double cx = 0.5, cy = 0.5, size = 0; // of the camera's picture, not mirrored
    };

    Kind kind = Kind::Enroll;
    Phase phase = Phase::Closed;
    int step = 0, total = 7;
    std::string message; // what to do, or how it ended
    std::string detail;  // under it
    std::optional<Face> face;
    bool good = false; // the face is where it should be
    // 8-bit grey, side x side, as the camera sees it. Kept in memory only.
    std::vector<uint8_t> preview;
    int previewSide = 0;

    static LumenIdScan begin(Kind kind);
    bool open() const { return phase != Phase::Closed; }
    bool running() const { return phase == Phase::Authorizing || phase == Phase::Scanning; }

    // Takes one line of output. False when it says nothing new.
    bool take(std::string_view line);
    // The program ended. Only matters when it had not said how it went.
    void ended(int exitCode, std::string_view errors);

    private:
    void finish(Phase phase, std::string message, std::string detail);
};

std::optional<std::vector<uint8_t>> decodeBase64(std::string_view text);
