#include "person_view.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace os_lock {

PersonView::PersonView(const std::string &name, const std::string &avatarPath, std::function<void()> press)
    : button_(makeTarget(std::move(press))) {
    name_->setText(name);
    std::error_code error;
    const auto photo = std::filesystem::is_regular_file(avatarPath, error) ? uiui::Image::fromFile(avatarPath) : nullptr;
    if (!photo) {
        picture_ = makeView<Glyph>("person.crop.circle.fill", kPicture);
        picture_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        return;
    }
    picture_ = std::make_shared<uiui::ImageView>(photo);
    picture_->setUserInteractionEnabled(false);
    picture_->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
    picture_->setClipsToBounds(true);
    picture_->layer()->setCornerRadius(kPicture / 2);
}

void PersonView::assemble() {
    addSubview(picture_);
    addSubview(name_);
    addSubview(button_);
}

void PersonView::layoutSubviews() {
    const double width = bounds().size.width;
    const auto picture = snapped({(width - kPicture) / 2, 0, kPicture, kPicture}, *this);
    picture_->setFrame(picture);
    button_->setFrame(picture);
    name_->setFrame(snapped({0, kPicture + 8, width, 24}, *this));
}

} // namespace os_lock
