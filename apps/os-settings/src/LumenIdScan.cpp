#include "LumenIdScan.h"
#include "os_services/json.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>

using os_services::Json;

std::string LumenIdProfile::summary() const {
    std::string text;
    if (createdAt > 0) {
        const time_t at = time_t(createdAt);
        tm local{};
        localtime_r(&at, &local);
        text = std::to_string(local.tm_year + 1900) + "년 " + std::to_string(local.tm_mon + 1) + "월 " +
               std::to_string(local.tm_mday) + "일 등록 · ";
    }
    return text + "얼굴 샘플 " + std::to_string(samples) + "개";
}

std::string nextLumenIdLabel(const std::vector<LumenIdProfile> &profiles) {
    const auto taken = [&profiles](const std::string &label) {
        return std::ranges::any_of(profiles, [&label](const auto &p) { return p.label == label; });
    };
    if (!taken("기본 얼굴")) return "기본 얼굴";
    for (int number = 1;; ++number) {
        const auto label = "추가 얼굴 " + std::to_string(number);
        if (!taken(label)) return label;
    }
}

std::optional<std::vector<uint8_t>> decodeBase64(std::string_view text) {
    static constexpr auto values = [] {
        std::array<int8_t, 256> table{};
        table.fill(-1);
        constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (size_t index = 0; index < alphabet.size(); ++index) table[uint8_t(alphabet[index])] = int8_t(index);
        return table;
    }();
    if (text.size() % 4 != 0) return {};
    for (int padding = 0; padding < 2 && text.ends_with('='); ++padding) text.remove_suffix(1);
    std::vector<uint8_t> bytes;
    bytes.reserve(text.size() * 3 / 4);
    uint32_t bits = 0;
    int count = 0;
    for (const char c : text) {
        const int value = values[uint8_t(c)];
        if (value < 0) return {};
        bits = bits << 6 | uint32_t(value);
        if ((count += 6) >= 8) bytes.push_back(uint8_t(bits >> (count -= 8)));
    }
    return bytes;
}

LumenIdScan LumenIdScan::begin(Kind kind) {
    LumenIdScan scan;
    scan.kind = kind;
    if (kind == Kind::Enroll) {
        scan.phase = Phase::Authorizing;
        scan.message = "관리자 인증을 기다리는 중이에요";
        scan.detail = "인증이 끝나면 카메라를 바라봐 주세요";
    } else {
        scan.phase = Phase::Scanning;
        scan.message = "카메라를 바라봐 주세요";
    }
    return scan;
}

void LumenIdScan::finish(Phase next, std::string text, std::string more) {
    phase = next;
    message = std::move(text);
    detail = std::move(more);
    face.reset();
    good = false;
    // Nobody needs the picture any longer
    preview.clear();
    preview.shrink_to_fit();
    previewSide = 0;
}

bool LumenIdScan::take(std::string_view line) {
    if (!running()) return false;
    const auto json = Json::parse(line);
    if (!json || !json->isObject()) return false;
    const auto &j = *json;
    const auto event = j["event"].string();

    if (event == "frame") {
        phase = Phase::Scanning;
        if (kind == Kind::Enroll) {
            total = std::clamp(int(j["total"].integer(total)), 1, 12);
            step = std::clamp(int(j["step"].integer(step)), 0, total);
            if (const auto text = j["message"].string(); !text.empty()) message = text;
            detail.clear();
        }
        const auto state = j["state"].string();
        if (j["detected"].boolean()) {
            face = Face{std::clamp(j["cx"].number(0.5), 0.0, 1.0), std::clamp(j["cy"].number(0.5), 0.0, 1.0),
                        std::clamp(j["size"].number(), 0.0, 1.5)};
        } else {
            face.reset();
        }
        good = face && (state == "ready" || state == "settle" || state == "turn");
        const int side = int(j["previewSide"].integer());
        if (auto pixels = decodeBase64(j["preview"].string());
            pixels && side >= 16 && side <= 512 && pixels->size() == size_t(side) * size_t(side)) {
            preview = std::move(*pixels);
            previewSide = side;
        }
        return true;
    }
    if (event == "progress") {
        phase = Phase::Scanning;
        total = std::clamp(int(j["total"].integer(total)), 1, 12);
        step = std::clamp(int(j["step"].integer(step)), 0, total);
        message = j["message"].string(message);
        detail.clear();
        return true;
    }
    if (event == "scanning" || event == "face_detected") {
        phase = Phase::Scanning;
        message = event == "scanning" ? "카메라를 바라봐 주세요" : "얼굴을 확인하는 중…";
        return true;
    }
    if (event == "enrolled") {
        step = total;
        finish(Phase::Done, "Lumen ID가 준비되었어요", "이제 화면을 바라보기만 하면 잠금이 풀려요");
        return true;
    }
    if (event == "matched") {
        step = total;
        finish(Phase::Done, "얼굴을 알아봤어요",
               "일치도 " + std::to_string(std::lround(j["score"].number() * 100)) + "% · " +
                   std::to_string(j["elapsedMs"].integer()) + " ms");
        return true;
    }
    if (event == "not_recognized") {
        finish(Phase::Failed, "등록된 얼굴과 달라요",
               "가장 높은 일치도 " + std::to_string(std::lround(j["bestScore"].number() * 100)) +
                   "% · 자주 이러면 지금 모습을 추가로 등록해 보세요");
        return true;
    }
    if (event == "cancelled") {
        finish(Phase::Failed, "취소했어요", "");
        return true;
    }
    const bool refused = j["ok"].isBool() && !j["ok"].boolean(); // the daemon could not be reached
    if (event == "timeout" || event == "error" || event == "unavailable" || refused) {
        const auto reason = event == "timeout" ? event : j[refused ? "error" : "reason"].string();
        const auto why = j["detail"].string();
        if (reason == "timeout") {
            finish(Phase::Failed, why == "incomplete" ? "끝까지 등록하지 못했어요" : "얼굴을 찾지 못했어요",
                   why == "dark"         ? "카메라가 가려지지 않았는지 확인하고 다시 시도해 주세요"
                   : why == "incomplete" ? "얼굴을 원 안에 두고 안내에 따라 고개를 움직여 주세요"
                                         : "화면에서 40~60cm 떨어져 카메라를 바라봐 주세요");
        } else if (reason == "not_enrolled") {
            finish(Phase::Failed, "등록된 얼굴이 없어요", "먼저 얼굴을 등록해 주세요");
        } else if (reason == "disabled") {
            finish(Phase::Failed, "Lumen ID가 꺼져 있어요", "켜고 나서 다시 시도해 주세요");
        } else if (reason == "daemon_unavailable") {
            finish(Phase::Failed, "Lumen ID 서비스가 응답하지 않아요", "lumen-idd.socket이 켜져 있는지 확인해 주세요");
        } else if (reason == "IR camera not found") {
            finish(Phase::Failed, "적외선 카메라를 찾지 못했어요", "카메라가 꺼져 있지 않은지 확인해 주세요");
        } else {
            finish(Phase::Failed, kind == Kind::Enroll ? "얼굴을 등록하지 못했어요" : "인식을 시작하지 못했어요", reason);
        }
        return true;
    }
    return false;
}

void LumenIdScan::ended(int exitCode, std::string_view errors) {
    if (!running()) return;
    // pkexec: 126 when the question was dismissed, 127 when the answer was wrong
    if (phase == Phase::Authorizing && (exitCode == 126 || exitCode == 127)) {
        finish(Phase::Failed, "관리자 인증을 하지 않았어요", "얼굴 정보는 관리자만 바꿀 수 있어요");
        return;
    }
    const auto end = errors.find_last_not_of(" \n\r\t");
    finish(Phase::Failed, kind == Kind::Enroll ? "얼굴을 등록하지 못했어요" : "인식을 끝내지 못했어요",
           end == std::string_view::npos ? "Lumen ID가 갑자기 멈췄어요" : std::string(errors.substr(0, end + 1)));
}
