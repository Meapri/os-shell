#pragma once

#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUiLinux/EventLoop.h"
#include "view_helpers.hpp"

namespace os_lock {

// The row under the name. A drop of clear glass takes the password; once a face was recognized the glass is gone, and
// the same place says how to go on. It is told a count only: Secret and PasswordInput stay in the controller.
class PasswordField final : public uiui::View {
public:
    static constexpr double kWidth = 312, kHeight = 52;
    static constexpr size_t kVisibleDots = 18;
    enum class Mode { Entry, WaitForKey, Hidden };

    PasswordField(uiui::wayland::EventLoop &loop, std::function<void()> submit, std::function<void()> dismiss);
    void assemble();
    void setMode(Mode mode);
    void setCharacters(size_t count);
    void setChecking(bool checking);
    size_t shownDots() const { return count_; }
    Mode mode() const { return mode_; }
    const auto &submitButton() const { return submit_; }
    const auto &dismissButton() const { return dismiss_; }

protected:
    void layoutSubviews() override;

private:
    void refresh();

    std::shared_ptr<Glass> glass_ = makeView<Glass>(uiui::GlassEffectStyle::Clear, kHeight / 2);
    std::shared_ptr<Caption> hint_ = makeView<Caption>(type::control, onjeom::sub, true);
    std::shared_ptr<Caption> dots_ = makeView<Caption>(Type{19, 24, uiui::FontWeight::Medium}, onjeom::ink, true);
    std::shared_ptr<uiui::View> caret_ = std::make_shared<uiui::View>();
    std::shared_ptr<LensButton> submit_, dismiss_;
    std::shared_ptr<uiui::ActivityIndicatorView> spinner_ = std::make_shared<uiui::ActivityIndicatorView>();
    uiui::wayland::Timer progressDelay_;
    Mode mode_ = Mode::Entry;
    size_t count_ = 0;
    bool checking_ = false;
};

} // namespace os_lock
