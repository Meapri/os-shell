#include "media_card.hpp"

#include <filesystem>
#include <system_error>

namespace os_lock {
namespace {

using uiui::ButtonConfiguration;

constexpr double kInset = 8, kArt = MediaCard::kHeight - 2 * kInset, kControl = 36, kEnd = 12;

uiui::ButtonConfiguration control(const char *glyph) {
    return buttonStyle(ButtonConfiguration::Style::Plain, glyph, 17, kControl / 2);
}

int hexDigit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

} // namespace

const os_services::MediaPlayer *playerToShow(const os_services::MediaPlayer *active, bool shown) {
    using Status = os_services::MediaPlayer::Status;
    if (!active || active->status == Status::Stopped) return nullptr;
    return active->status == Status::Playing || shown ? active : nullptr;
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
    cover_->layer()->setCornerRadius(kArt / 2);
    cover_->setClipsToBounds(true);
    previous_ = makeButton(control("backward.fill"), std::move(actions.previous));
    play_ = makeButton(control("play.fill"), std::move(actions.playPause));
    next_ = makeButton(control("forward.fill"), std::move(actions.next));
}

void MediaCard::assemble() {
    addSubview(glass_);
    for (const std::shared_ptr<uiui::View> &view : std::initializer_list<std::shared_ptr<uiui::View>>{
             cover_, title_, artist_, previous_, play_, next_}) {
        glass_->contentView()->addSubview(view);
    }
}

void MediaCard::showArt(const std::string &url) {
    if (url == artUrl_) return;
    artUrl_ = url;
    const auto path = localArtPath(url);
    std::error_code error;
    cover_->setImage(std::filesystem::is_regular_file(path, error) ? uiui::Image::fromFile(path) : nullptr);
}

void MediaCard::show(const os_services::MediaPlayer *player, bool animated) {
    if (player) {
        title_->setText(player->title.empty() ? player->identity : player->title);
        artist_->setText(player->artist.empty() ? player->album : player->artist);
        showArt(player->artUrl);
        previous_->setEnabled(player->canGoPrevious);
        next_->setEnabled(player->canGoNext);
        play_->setEnabled(player->playing() ? player->canPause : player->canPlay);
        if (playing_ != player->playing()) play_->setConfiguration(control(player->playing() ? "pause.fill" : "play.fill"));
        playing_ = player->playing();
        setNeedsLayout();
    }
    const bool show = player != nullptr;
    if (shown_ == show) return;
    shown_ = show;
    setUserInteractionEnabled(show);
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
        const auto self = std::static_pointer_cast<MediaCard>(weak.lock());
        if (finished && self && !self->shown_) self->setHidden(true);
    });
}

void MediaCard::setFits(bool fits) {
    fits_ = fits;
    glass_->setHidden(!fits);
}

void MediaCard::layoutSubviews() {
    const double width = bounds().size.width;
    glass_->setFrame(bounds());
    // No cover, no gap where it would be
    cover_->setHidden(!cover_->image());
    cover_->setFrame({kInset, kInset, kArt, kArt});
    const double buttons = width - kEnd - 3 * kControl;
    const double x = cover_->image() ? kInset + kArt + 12 : 20, room = buttons - 10 - x;
    const bool credited = !artist_->text().empty();
    title_->setFrame(snapped({x, credited ? 9. : 18., room, 20}, *this));
    artist_->setFrame(snapped({x, 29, room, 18}, *this));
    double at = buttons;
    for (const auto &button : {previous_, play_, next_}) {
        button->setFrame({at, (kHeight - kControl) / 2, kControl, kControl});
        at += kControl;
    }
}

std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> MediaCard::controls() const {
    if (!shown_ || !fits_) return {};
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> result;
    for (const auto &[name, button] : {std::pair{"media/previous", previous_}, {"media/play", play_}, {"media/next", next_}}) {
        if (button->isEnabled()) result.emplace_back(name, button);
    }
    return result;
}

} // namespace os_lock
