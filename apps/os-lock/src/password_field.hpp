#pragma once

#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUiLinux/EventLoop.h"
#include "UiUiLinux/LinuxTextField.h"
#include "view_helpers.hpp"

#include <functional>
#include <memory>
#include <string>

namespace os_lock {

// The foot of the screen: one quiet line that says how to sign in. Once somebody types, or presses it, it becomes a capsule
// of Regular glass for the password, and what there is to say moves below that.
//
// The capsule is told a count only: what is typed stays in the controller's Secret and is never a string here. So the text
// field shows dots and never takes the keyboard.
class PasswordField final : public uiui::View {
public:
    static constexpr double kCapsule = 208, kCapsuleHeight = 38;
    static constexpr double kWidth = 600, kHeight = kCapsuleHeight + 6 + 36; // with what is said below
    static constexpr size_t kVisibleDots = 18;
    enum class Mode { Entry, WaitForKey, Hidden };

    PasswordField(uiui::wayland::EventLoop &loop, std::function<void()> submit, std::function<void()> pressHint);
    void assemble();
    void setMode(Mode mode);
    void setOpen(bool open);
    void setCharacters(size_t count);
    void setChecking(bool checking);
    // The line, and whether it can be pressed
    void setHint(const std::string &text, bool pressable);

    size_t shownDots() const { return count_; }
    Mode mode() const { return mode_; }
    bool isOpen() const { return open_; }
    const std::string &hint() const { return hint_->text(); }
    const std::shared_ptr<uiui::Button> &submitButton() const { return submit_; }
    const std::shared_ptr<uiui::Button> &hintButton() const { return press_; }

protected:
    void layoutSubviews() override;

private:
    void refresh();
    void morph();
    void arrange();

    std::shared_ptr<uiui::VisualEffectView> glass_ = regularGlass(kCapsuleHeight / 2);
    std::shared_ptr<uiui::View> content_ = std::make_shared<uiui::View>();
    std::shared_ptr<uiui::LinuxTextField> dots_ = std::make_shared<uiui::LinuxTextField>();
    std::shared_ptr<uiui::Button> submit_, press_;
    std::shared_ptr<uiui::ActivityIndicatorView> spinner_ = std::make_shared<uiui::ActivityIndicatorView>();
    std::shared_ptr<Caption> hint_ = makeView<Caption>(Surface::Wallpaper, 13, uiui::FontWeight::Semibold);
    uiui::wayland::Timer progressDelay_;
    Mode mode_ = Mode::Entry;
    size_t count_ = 0;
    int generation_ = 0;
    bool open_ = false, checking_ = false;
};

} // namespace os_lock
