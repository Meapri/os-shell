#pragma once

#include "view_helpers.hpp"

#include <functional>
#include <string>

namespace os_lock {

// Whose screen this is: the account's picture, and its own name below it. Pressed, it asks for the password.
class PersonView final : public uiui::View {
public:
    static constexpr double kPicture = 60, kWidth = 320, kHeight = kPicture + 8 + 24;

    PersonView(const std::string &name, const std::string &avatarPath, std::function<void()> press);
    void assemble();
    const std::shared_ptr<uiui::Button> &button() const { return button_; }

protected:
    void layoutSubviews() override;

private:
    std::shared_ptr<Caption> name_ = makeView<Caption>(Surface::Wallpaper, 17, uiui::FontWeight::Semibold);
    std::shared_ptr<uiui::ImageView> picture_;
    std::shared_ptr<uiui::Button> button_;
};

} // namespace os_lock
