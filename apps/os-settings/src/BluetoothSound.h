// How a Bluetooth headset is sent its sound: the codecs it shares with this machine, as PipeWire offers them.
#pragma once

#include <string>
#include <string_view>
#include <vector>

struct BluetoothCodec {
    std::string profile{}; // of the card, as `pactl set-card-profile` takes it
    std::string name{}, detail{};
    bool active = false;
    bool call = false; // the hands-free profile
    bool operator==(const BluetoothCodec &) const = default;
};

struct BluetoothSound {
    std::string card{}, address{};
    std::vector<BluetoothCodec> codecs{}; // the best first
    // The one in use, or null when the device plays nothing
    const BluetoothCodec *active() const;
    bool operator==(const BluetoothSound &) const = default;
};

// From `pactl -f json list cards`. Everything that is not Bluetooth is left out.
std::vector<BluetoothSound> parseBluetoothSound(std::string_view json);
