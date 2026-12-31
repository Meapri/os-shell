#include "BluetoothSound.h"
#include "os_services/json.hpp"
#include <algorithm>
#include <array>
#include <optional>

using os_services::Json;

namespace {
struct Known {
    std::string_view id;    // in the profile's name
    std::string_view label; // in its description
    const char *name, *detail;
};

// PipeWire leaves the codec out of the name of the best profile, so its description has to tell.
// A label that is the beginning of another one comes after it.
constexpr std::array kCodecs{
    Known{"ldac", "LDAC", "LDAC", "신호가 좋으면 최대 990kbps로 들려줘요"},
    Known{"aptx_hd", "aptX HD", "aptX HD", "24비트로 들려줘요"},
    Known{"aptx_ll_duplex", "", "aptX LL · 마이크", "지연이 짧고 마이크도 함께 써요"},
    Known{"aptx_ll", "aptX-LL", "aptX LL", "지연이 짧아 영상과 게임에 맞아요"},
    Known{"aptx", "aptX", "aptX", "16비트로 들려줘요"},
    Known{"aac_eld", "AAC-ELD", "AAC-ELD", "지연이 짧은 AAC예요"},
    Known{"aac", "AAC", "AAC", "아이폰과 에어팟이 쓰는 방식이에요"},
    Known{"sbc_xq", "SBC-XQ", "SBC-XQ", "SBC보다 더 많은 데이터로 들려줘요"},
    Known{"sbc", "SBC", "SBC", "모든 기기가 지원하는 기본 방식이에요"},
    Known{"faststream_duplex", "", "FastStream · 마이크", "지연이 짧고 마이크도 함께 써요"},
    Known{"faststream", "FastStream", "FastStream", "지연이 짧은 SBC예요"},
    Known{"lc3", "LC3", "LC3", ""},
    Known{"opus_05", "Opus 05", "Opus 05", "PipeWire끼리 쓰는 방식이에요"},
    Known{"opus_g", "Opus", "Opus", "구글 기기가 쓰는 방식이에요"},
};

constexpr std::string_view kPlay[] = {"a2dp-sink", "a2dp-duplex"};
constexpr std::string_view kLe[] = {"bap-duplex", "bap-sink"};
constexpr std::string_view kCall = "headset-head-unit";

// What follows `base` in "base" or "base-codec"; nothing when it is another profile
std::optional<std::string_view> codecIn(std::string_view profile, std::string_view base) {
    if (!profile.starts_with(base)) return {};
    profile.remove_prefix(base.size());
    if (profile.empty()) return profile;
    if (profile.front() != '-') return {};
    return profile.substr(1);
}

template <size_t N>
std::optional<std::string_view> codecIn(std::string_view profile, const std::string_view (&bases)[N]) {
    for (const auto base : bases)
        if (const auto codec = codecIn(profile, base)) return codec;
    return {};
}

BluetoothCodec playback(std::string_view codec, const std::string &description) {
    for (const auto &known : kCodecs) {
        const bool is = codec.empty() ? !known.label.empty() && description.find(known.label) != std::string::npos
                                      : codec == known.id;
        if (is) return {.name = known.name, .detail = known.detail};
    }
    return {.name = codec.empty() ? "기본 코덱" : std::string(codec)};
}

struct Found {
    BluetoothCodec codec;
    int64_t priority = 0;
};

std::optional<BluetoothCodec> read(const std::string &profile, const std::string &description) {
    if (codecIn(profile, kCall))
        return BluetoothCodec{.name = "핸즈프리", .detail = "통화할 때처럼 마이크를 쓰고, 음질은 낮아져요", .call = true};
    if (codecIn(profile, kLe)) {
        const bool microphone = profile.starts_with("bap-duplex");
        return BluetoothCodec{.name = microphone ? "LE Audio (LC3)" : "LE Audio (LC3) · 소리만",
                              .detail = microphone ? "소리와 마이크를 함께 써요" : "마이크 없이 들려줘요"};
    }
    if (const auto codec = codecIn(profile, kPlay)) return playback(*codec, description);
    if (profile == "asha-sink") return BluetoothCodec{.name = "ASHA", .detail = "보청기로 들려줘요"};
    return {}; // off, or the device is the one that plays
}
} // namespace

const BluetoothCodec *BluetoothSound::active() const {
    const auto found = std::ranges::find_if(codecs, &BluetoothCodec::active);
    return found == codecs.end() ? nullptr : &*found;
}

std::vector<BluetoothSound> parseBluetoothSound(std::string_view json) {
    std::vector<BluetoothSound> out;
    const auto cards = Json::parse(json);
    if (!cards) return out;
    for (const auto &card : cards->items()) {
        BluetoothSound sound{.card = card["name"].string(), .address = card["properties"]["api.bluez5.address"].string()};
        if (sound.card.empty() || sound.address.empty()) continue;
        const auto active = card["active_profile"].string();
        std::vector<Found> found;
        for (const auto &[name, profile] : card["profiles"].members()) {
            auto codec = read(name, profile["description"].string());
            if (!codec || (profile["available"].isBool() && !profile["available"].boolean())) continue;
            codec->profile = name;
            codec->active = name == active;
            found.push_back({std::move(*codec), profile["priority"].integer()});
        }
        std::ranges::stable_sort(found, std::greater{}, &Found::priority);
        for (auto &[codec, priority] : found) {
            // Hands-free has a profile for every codec of calls. One is enough, and PipeWire's first is the best.
            const auto same = std::ranges::find(sound.codecs, codec.name, &BluetoothCodec::name);
            if (same == sound.codecs.end()) sound.codecs.push_back(std::move(codec));
            else if (codec.active) same->active = true, same->profile = codec.profile;
        }
        if (!sound.codecs.empty()) out.push_back(std::move(sound));
    }
    return out;
}
