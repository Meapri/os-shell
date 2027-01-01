// The glass capsule: placeholder, dots, submit button, spinner and the shake. It is told how many characters
// there are and never sees them.
#pragma once

#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "view_helpers.hpp"

#include <array>

namespace os_lock {

class PasswordField final : public uiui::View {
public:
    static constexpr double kWidth = 248, kHeight = 38;
    static constexpr size_t kVisibleDots = 18;

    explicit PasswordField(std::function<void()> submit);
    void assemble();

    void setCharacters(size_t count);
    void setChecking(bool checking);
    void shake();
    size_t shownDots() const { return std::min(count_, kVisibleDots); }
    const std::shared_ptr<PressableView> &submitButton() const { return submit_; }

protected:
    void layoutSubviews() override;

private:
    void updateState();
    void slide(double from);

    std::shared_ptr<uiui::VisualEffectView> glass_ = makeGlass(kHeight / 2);
    std::shared_ptr<uiui::Label> placeholder_;
    std::shared_ptr<uiui::View> window_ = std::make_shared<uiui::View>(), strip_ = std::make_shared<uiui::View>();
    std::array<std::shared_ptr<uiui::View>, kVisibleDots> dots_;
    std::shared_ptr<PressableView> submit_;
    std::shared_ptr<SymbolView> arrow_;
    std::shared_ptr<uiui::ActivityIndicatorView> spinner_;
    size_t count_ = 0;
    bool checking_ = false;
};

} // namespace os_lock
