// What the keys do to the password. Keys come straight from the seat; no input method ever sees them.
#pragma once

#include "UiUiLinux/InputEvents.h"
#include "secret.hpp"

namespace os_lock {

class PasswordInput {
public:
    enum class Effect { None, Inserted, Removed, Cleared, Submit };

    // Also updates capsLock(), with every key, pressed or released
    Effect handle(const uiui::wayland::KeyInput &key);
    // Only follows Caps Lock, while the password cannot be edited
    void track(const uiui::wayland::KeyInput &key);

    bool capsLock() const { return capsLock_; }
    void setCapsLock(bool on) { capsLock_ = on; }

    const Secret &secret() const { return secret_; }
    void clear() { secret_.clear(); }
    // Leaves it empty
    Secret take();

private:
    Secret secret_;
    bool capsLock_ = false;
};

// Whether Caps Lock is on now, from the keyboards' LEDs: the seat only tells with the first key.
bool capsLockFromLeds(const char *directory = "/sys/class/leds");

} // namespace os_lock
