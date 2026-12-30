#include "media_card.hpp"

#include <filesystem>

namespace os_lock {
namespace {

constexpr double kInset = 20, kArt = 48, kText = kInset + kArt + 12, kControl = 40;

int hexDigit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

} // namespace

const os_services::MediaPlayer *playerToShow(const os_services::MediaPlayer *active) {
    return active && active->status != os_services::MediaPlayer::Status::Stopped ? active : nullptr;
}

std::string localArtPath(const std::string &url) {
    constexpr std::string_view kScheme = "file://";
    if (!url.starts_with(kScheme)) return {};
    const size_t start = url.find('/', kScheme.size());
    if (start == url.npos) return {};
    std::string path;
    for (size_t at = start; at < url.size(); ++at) {
        const int high = url[at] == '%' && at + 2 < url.size() ? hexDigit(url[at + 1]) : -1;
        const int low = high >= 0 ? hexDigit(url[at + 2]) : -1;
        if (low >= 0) {
            path += char(high * 16 + low);
            at += 2;
        } else {
            path += url[at];
        }
    }
    return path;
}

MediaCard::MediaCard(Actions actions) {
    setHidden(true);
    cover_->setUserInteractionEnabled(false);
    cover_->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
    cover_->layer()->setCornerRadius(kRadius - kInset);
    cover_->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    cover_->setClipsToBounds(true);
    previous_ = makeView<LensButton>(buttonStyle("backward.end.fill", 16, kControl / 2), std::move(actions.previous));
    play_ = makeView<LensButton>(buttonStyle("play.fill", 20, kControl / 2), std::move(actions.playPause));
    next_ = makeView<LensButton>(buttonStyle("forward.end.fill", 16, kControl / 2), std::move(actions.next));
}

void MediaCard::assemble() {
    addSubview(glass_);
    const auto content = glass_->contentView();
    for (const std::shared_ptr<uiui::View> &view : std::initializer_list<std::shared_ptr<uiui::View>>{
             cover_, title_, artist_, previous_, play_, next_}) {
        content->addSubview(view);
    }
}

void MediaCard::showArt(const std::string &url) {
    if (url == artUrl_) return;
    artUrl_ = url;
    const auto path = localArtPath(url);
    std::error_code error;
    cover_->setImage(std::filesystem::is_regular_file(path, error) ? uiui::Image::fromFile(path) : nullptr);
    setNeedsLayout();
}

void MediaCard::show(const os_services::MediaPlayer *player, bool animated) {
    if (player) {
        title_->setText(player->title.empty() ? player->identity : player->title);
        artist_->setText(player->artist.empty() ? player->album : player->artist);
        showArt(player->artUrl);
        previous_->setEnabled(player->canGoPrevious);
        next_->setEnabled(player->canGoNext);
        play_->setEnabled(player->playing() ? player->canPause : player->canPlay);
        play_->setConfiguration(buttonStyle(player->playing() ? "pause.fill" : "play.fill", 20, kControl / 2));
        // What a player cannot do is not there
        previous_->setHidden(!player->canGoPrevious);
        next_->setHidden(!player->canGoNext);
        setNeedsLayout();
    }
    const bool show = player != nullptr;
    if (shown_ == show) return;
    shown_ = show;
    setUserInteractionEnabled(show);
    if (!show) {
        for (const auto &button : {previous_, play_, next_}) button->resetFeedback();
    }
    if (!animated || !window()) {
        setHidden(!show);
        setAlpha(show ? 1 : 0);
        setTransform({});
        return;
    }
    const auto away = ipr::Transform3D::translation(0, 8);
    if (isHidden() && show) {
        setAlpha(0);
        setTransform(away);
        setHidden(false);
    }
    View::animate(show ? .16 : .11, 0, {uiui::AnimationCurve::EaseOut, 1, false, false, false, true}, [this, show, away] {
        setAlpha(show ? 1 : 0);
        setTransform(show ? ipr::Transform3D() : away);
    }, [weak = weak_from_this()](bool finished) {
        auto self = std::static_pointer_cast<MediaCard>(weak.lock());
        if (finished && self && !self->shown_) self->setHidden(true);
    });
}

void MediaCard::setFits(bool fits) {
    fits_ = fits;
    glass_->setHidden(!fits);
}

void MediaCard::layoutSubviews() {
    const double w = bounds().size.width;
    glass_->setFrame(bounds());
    // No cover, no gap where it would be
    const bool pictured = cover_->image() && w >= kWidth;
    cover_->setHidden(!pictured);
    cover_->setFrame({kInset, kInset, kArt, kArt});
    const double x = pictured ? kText : kInset, room = w - x - kInset;
    const bool credited = !artist_->text().empty();
    title_->setFrame(snapped({x, credited ? kInset : kInset + 12, room, 24}, *this));
    artist_->setFrame(snapped({x, kInset + 26, room, 20}, *this));
    // The first symbol's ink stands under the first letter
    double at = x - 11;
    for (const auto &button : {previous_, play_, next_}) {
        // Every one keeps its place, also while another is not there
        button->setFrame(snapped({at, kInset + kArt + 8, kControl, kControl}, *this));
        at += kControl + 8;
    }
}

std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> MediaCard::controls() const {
    if (!shown_ || !fits_) return {};
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> result;
    for (const auto &[name, button] : {std::pair{"media/previous", previous_}, {"media/play", play_}, {"media/next", next_}}) {
        if (!button->isHidden()) result.emplace_back(name, button);
    }
    return result;
}

} // namespace os_lock
