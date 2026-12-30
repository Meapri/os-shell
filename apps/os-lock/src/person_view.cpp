#include "person_view.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace os_lock {

PersonView::PersonView(const std::string &name, const std::string &avatarPath) {
    setUserInteractionEnabled(false);
    name_->setText(name);
    std::error_code error;
    if (!std::filesystem::is_regular_file(avatarPath, error)) return;
    auto picture = uiui::Image::fromFile(avatarPath);
    if (!picture) return;
    photo_ = std::make_shared<uiui::ImageView>(std::move(picture));
    photo_->setUserInteractionEnabled(false);
    photo_->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
    photo_->setClipsToBounds(true);
    photo_->layer()->setCornerRadius(kHeight / 2);
}

void PersonView::assemble() {
    addSubview(name_);
    if (photo_) addSubview(photo_);
}

void PersonView::layoutSubviews() {
    const double room = bounds().size.width - (photo_ ? kHeight + 12 : 0);
    const double width = std::min(name_->width() + 2, room);
    name_->setFrame(snapped({0, 0, width, kHeight}, *this));
    if (photo_) photo_->setFrame(snapped({width + 10, 0, kHeight, kHeight}, *this));
}

} // namespace os_lock
