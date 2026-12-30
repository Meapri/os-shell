#pragma once

#include "view_helpers.hpp"

#include <string>

namespace os_lock {

// Whose screen this is: the account's own name, and its picture beside it if there is one
class PersonView final : public uiui::View {
public:
    static constexpr double kHeight = 32;

    PersonView(const std::string &name, const std::string &avatarPath);
    void assemble();

protected:
    void layoutSubviews() override;

private:
    std::shared_ptr<Caption> name_ = makeView<Caption>(type::title, onjeom::ink);
    std::shared_ptr<uiui::ImageView> photo_;
};

} // namespace os_lock
