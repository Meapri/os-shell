#include "media_card.hpp"

#include <filesystem>

namespace os_lock {
namespace {

constexpr double kInset = 16, kArt = 56, kButton = 34;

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
    const size_t start = url.find('/', kScheme.size()); // skips a host name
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
    title_ = makeLabel(14.5, uiui::FontWeight::Semibold, ShellPalette::inkPrimary);
    artist_ = makeLabel(12.5, uiui::FontWeight::Medium, ShellPalette::inkSecondary);
    art_->setBackgroundColor(ink([](bool light) { return light ? uiui::Color(0, 0, 0, 0.08f) : uiui::Color(1, 1, 1, 0.12f); }));
    art_->layer()->setCornerRadius(12);
    art_->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    art_->setClipsToBounds(true);
    art_->setUserInteractionEnabled(false);
    note_ = makeView<SymbolView>("music.note", 24, ink(ShellPalette::inkSecondary));
    cover_->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
    cover_->setHidden(true);
    art_->addSubview(note_);
    art_->addSubview(cover_);
    const auto &content = glass_->contentView();
    content->addSubview(art_);
    content->addSubview(title_);
    content->addSubview(artist_);
    previous_ = makeButton("backward.fill", 16, std::move(actions.previous));
    play_ = makeButton("play.fill", 21, std::move(actions.playPause));
    next_ = makeButton("forward.fill", 16, std::move(actions.next));
}

void MediaCard::assemble() {
    addSubview(glass_);
    setAlpha(0);
    setHidden(true);
}

MediaCard::Button MediaCard::makeButton(const char *symbol, double pointSize, std::function<void()> action) {
    Button button{PressableView::create(kButton / 2), makeView<SymbolView>(symbol, pointSize, ink(ShellPalette::inkPrimary))};
    button.view->setFill({
        .rest = uiui::Color::clear(),
        .hovered = ink(ShellPalette::surfaceHover),
        .pressed = ink([](bool light) { return light ? uiui::Color(0, 0, 0, 0.16f) : uiui::Color(1, 1, 1, 0.26f); }),
    });
    button.view->onPrimary = std::move(action);
    button.icon->setBox({0, 0, kButton, kButton});
    button.view->addSubview(button.icon);
    glass_->contentView()->addSubview(button.view);
    return button;
}

void MediaCard::show(const os_services::MediaPlayer *player, bool animated) {
    if (player) {
        if (title_->text() != player->title) title_->setText(player->title.empty() ? player->identity : player->title);
        const auto &detail = player->artist.empty() ? player->identity : player->artist;
        if (artist_->text() != detail) artist_->setText(detail);
        if (playing_ != player->playing()) {
            playing_ = player->playing();
            play_.icon->setSymbol(playing_ ? "pause.fill" : "play.fill", 21);
        }
        const auto enable = [](const Button &button, bool enabled) {
            button.view->setUserInteractionEnabled(enabled);
            button.view->setAlpha(enabled ? 1 : 0.35);
        };
        enable(previous_, player->canGoPrevious);
        enable(next_, player->canGoNext);
        showArt(player->artUrl);
    }
    const bool shown = player != nullptr;
    if (shown == shown_) return;
    shown_ = shown;
    if (shown) setHidden(false);
    if (!animated) {
        setAlpha(shown ? 1 : 0);
        setHidden(!shown);
        return;
    }
    const uiui::AnimationOptions options(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animate(0.25, 0, options, [this, shown] { setAlpha(shown ? 1 : 0); },
                        [weak = weak_from_this()](bool) {
                            // It may be back by now
                            const auto card = std::static_pointer_cast<MediaCard>(weak.lock());
                            if (card && !card->shown_) card->setHidden(true);
                        });
}

void MediaCard::showArt(const std::string &url) {
    if (url == artUrl_) return;
    artUrl_ = url;
    const auto path = localArtPath(url);
    std::error_code error;
    const auto image = !path.empty() && std::filesystem::is_regular_file(path, error) ? uiui::Image::fromFile(path) : nullptr;
    cover_->setImage(image);
    cover_->setHidden(!image);
    note_->setHidden(image != nullptr);
}

std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> MediaCard::controls() const {
    return {{"media/previous", previous_.view}, {"media/play", play_.view}, {"media/next", next_.view}};
}

void MediaCard::layoutSubviews() {
    const auto size = bounds().size;
    glass_->setFrame({0, 0, size.width, size.height});
    art_->setFrame(snapped({kInset, (size.height - kArt) / 2, kArt, kArt}, *this));
    note_->setBox({0, 0, kArt, kArt});
    cover_->setFrame({0, 0, kArt, kArt});
    const double buttons = size.width - 12 - 3 * kButton - 2 * 2, text = kInset + kArt + 12;
    title_->setFrame(snapped({text, size.height / 2 - 20, buttons - text - 8, 20}, *this));
    artist_->setFrame(snapped({text, size.height / 2 + 2, buttons - text - 8, 18}, *this));
    double x = buttons;
    for (const auto *button : {&previous_, &play_, &next_}) {
        button->view->setFrame(snapped({x, (size.height - kButton) / 2, kButton, kButton}, *this));
        x += kButton + 2;
    }
}

} // namespace os_lock
