#pragma once

#include "os_services/mpris_service.hpp"
#include "view_helpers.hpp"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace os_lock {

// It comes when something plays. Paused from here it stays, so that it can go on, until its player stops or leaves.
const os_services::MediaPlayer *playerToShow(const os_services::MediaPlayer *active, bool shown);
std::string localArtPath(const std::string &url);

// What plays now, on one pill of Regular glass above the person
class MediaCard final : public uiui::View {
public:
    static constexpr double kWidth = 300, kHeight = 56;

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
    void showArt(const std::string &url);

    std::shared_ptr<uiui::VisualEffectView> glass_ = regularGlass(kHeight / 2);
    std::shared_ptr<uiui::ImageView> cover_ = std::make_shared<uiui::ImageView>();
    std::shared_ptr<Caption> title_ = makeView<Caption>(Surface::Glass, 15, uiui::FontWeight::Semibold, uiui::TextAlignment::Left);
    std::shared_ptr<Caption> artist_ = makeView<Caption>(Surface::Glass, 13, uiui::FontWeight::Medium, uiui::TextAlignment::Left);
    std::shared_ptr<uiui::Button> previous_, play_, next_;
    std::string artUrl_;
    bool shown_ = false, fits_ = true, playing_ = false;
};

} // namespace os_lock
