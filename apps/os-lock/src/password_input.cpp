#include "password_input.hpp"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <filesystem>
#include <fstream>
#include <utility>

namespace os_lock {

using namespace uiui::wayland;

void PasswordInput::track(const KeyInput &key) {
    if (key.keysym != XKB_KEY_Caps_Lock) {
        capsLock_ = key.modifiers & ModifierCapsLock;
    } else if (key.pressed && !key.repeats) {
        // The new state follows after the key, so the event still has the old one. Its release may, too.
        capsLock_ = !(key.modifiers & ModifierCapsLock);
    }
}

PasswordInput::Effect PasswordInput::handle(const KeyInput &key) {
    track(key);
    if (!key.pressed) return Effect::None;
    const bool control = key.modifiers & ModifierControl;
    const auto clear = [this] {
        const bool had = !secret_.empty();
        secret_.clear();
        return had ? Effect::Cleared : Effect::None;
    };
    switch (key.keysym) {
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter: return key.repeats ? Effect::None : Effect::Submit;
    case XKB_KEY_BackSpace: return secret_.removeLastCharacter() ? Effect::Removed : Effect::None;
    case XKB_KEY_Escape: return clear();
    case XKB_KEY_u:
    case XKB_KEY_U:
        if (control) return clear();
        break;
    default: break;
    }
    if (key.text.empty() || key.modifiers & (ModifierControl | ModifierAlt | ModifierLogo)) return Effect::None;
    return secret_.append(key.text) ? Effect::Inserted : Effect::None;
}

Secret PasswordInput::take() {
    return std::exchange(secret_, Secret());
}

bool capsLockFromLeds(const char *directory) {
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator(directory, error)) {
        if (!entry.path().filename().string().ends_with("::capslock")) continue;
        int brightness = 0;
        if (std::ifstream(entry.path() / "brightness") >> brightness && brightness > 0) return true;
    }
    return false;
}

} // namespace os_lock
