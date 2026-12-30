#pragma once

#include "os_services/mpris_service.hpp"
#include "view_helpers.hpp"

#include <vector>

namespace os_lock {

const os_services::MediaPlayer *playerToShow(const os_services::MediaPlayer *active);
std::string localArtPath(const std::string &url);

// What plays now, on regular glass. The cover, the words and the buttons lie on it directly.
class MediaCard final : public uiui::View {
public:
    static constexpr double kWidth = 320, kHeight = 128;
    static constexpr double kLeast = 176; // without the cover

    struct Actions {
        std::function<void()> previous, playPause, next;
    };
    explicit MediaCard(Actions actions);
    void assemble();
    void show(const os_services::MediaPlayer *player, bool animated);
    bool isShown() const { return shown_; }
    // On a screen without room for it, it is not drawn
    void setFits(bool fits);
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> controls() const;

protected:
    void layoutSubviews() override;

private:
    static constexpr double kRadius = 28;
    void showArt(const std::string &url);

    std::shared_ptr<Glass> glass_ = makeView<Glass>(uiui::GlassEffectStyle::Regular, kRadius);
    std::shared_ptr<uiui::ImageView> cover_ = std::make_shared<uiui::ImageView>();
    std::shared_ptr<Caption> title_ = makeView<Caption>(type::name, onjeom::ink, true);
    std::shared_ptr<Caption> artist_ = makeView<Caption>(type::label, onjeom::sub, true);
    std::shared_ptr<LensButton> previous_, play_, next_;
    std::string artUrl_;
    bool shown_ = false, fits_ = true;
};

} // namespace os_lock
