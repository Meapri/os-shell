// What is playing, with its controls.
#pragma once

#include "os_services/mpris_service.hpp"
#include "view_helpers.hpp"

namespace os_lock {

// Nothing for null, and for a player that has stopped: browsers keep one around for every tab that ever
// made a sound.
const os_services::MediaPlayer *playerToShow(const os_services::MediaPlayer *active);

// The path of a file:// URL, "" for any other: the lock screen makes no requests.
std::string localArtPath(const std::string &url);

class MediaCard final : public uiui::View {
public:
    static constexpr double kWidth = 312, kHeight = 72;

    struct Actions {
        std::function<void()> previous, playPause, next;
    };
    explicit MediaCard(Actions actions);
    void assemble();

    void show(const os_services::MediaPlayer *player, bool animated);
    bool isShown() const { return shown_; }
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> controls() const;

protected:
    void layoutSubviews() override;

private:
    struct Button {
        std::shared_ptr<PressableView> view;
        std::shared_ptr<SymbolView> icon;
    };
    Button makeButton(const char *symbol, double pointSize, std::function<void()> action);
    void showArt(const std::string &url);

    std::shared_ptr<uiui::VisualEffectView> glass_ = makeGlass(18);
    std::shared_ptr<uiui::View> art_ = std::make_shared<uiui::View>();
    std::shared_ptr<SymbolView> note_;
    std::shared_ptr<uiui::ImageView> cover_ = std::make_shared<uiui::ImageView>();
    std::shared_ptr<uiui::Label> title_, artist_;
    Button previous_, play_, next_;
    std::string artUrl_;
    bool shown_ = false, playing_ = false;
};

} // namespace os_lock
