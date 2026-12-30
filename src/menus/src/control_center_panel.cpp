#include "os_shell/menus/control_center_panel.hpp"

#include "kit.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "UiUi/Views/Slider/Slider.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace os_shell {

using namespace uiui;
using namespace menus;
namespace wl = uiui::wayland;
using os_services::Notification;

namespace {
constexpr wl::Size kSize{396, 610};
constexpr double kWidth = kSize.width;
constexpr double kRadius = 22;
constexpr double kGap = 10;
constexpr double kInset = 16;
constexpr double kInner = kWidth - 2 * kInset;

constexpr double kHeaderHeight = 46;
constexpr double kEmptyHeight = 58;
constexpr double kRowHeight = 66;
constexpr double kRowGap = 6;
constexpr double kRowWidth = kWidth - 24;

constexpr double kTileGap = 8;
constexpr double kTileWidth = (kInner - 2 * kTileGap) / 3;
constexpr double kTileHeight = 78;
constexpr double kSlidersY = kInset + 2 * kTileHeight + kTileGap + 10;
constexpr double kSliderHeight = 40;
constexpr double kMediaY = kSlidersY + 2 * kSliderHeight + 6;
constexpr double kMediaHeight = 60;
constexpr double kFooterHeight = 48;

template <typename V> std::shared_ptr<V> add(View &parent, std::shared_ptr<V> view, ipr::Rect frame) {
    view->setFrame(frame);
    parent.addSubview(view);
    return view;
}

std::string percent(double value) { return std::to_string(std::lround(value * 100)) + "%"; }

// "file:///tmp/a%20b.png" -> "/tmp/a b.png". Empty for anything that is not a local file.
std::string localPath(std::string_view url) {
    if (url.starts_with('/')) return std::string(url);
    if (!url.starts_with("file://")) return {};
    url.remove_prefix(7);
    url.remove_prefix(std::min(url.find('/'), url.size())); // a host name
    std::string path;
    const auto digit = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    for (size_t i = 0; i < url.size(); ++i) {
        if (url[i] == '%' && i + 2 < url.size() && digit(url[i + 1]) >= 0 && digit(url[i + 2]) >= 0) {
            path += char(digit(url[i + 1]) * 16 + digit(url[i + 2]));
            i += 2;
        } else {
            path += url[i];
        }
    }
    return path;
}
} // namespace

struct ControlCenterPanel::Impl {
    struct TileView {
        std::shared_ptr<Tile> tile = Tile::create(16);
        std::shared_ptr<ImageView> icon = makeSymbol(ink::primary());
        std::shared_ptr<Label> title = makeLabel(12.5, FontWeight::Semibold, ink::primary());
        std::shared_ptr<Label> status = makeLabel(11, FontWeight::Regular, ink::muted());
        std::optional<QuickTile> shown;
    };

    struct SliderRow {
        std::shared_ptr<Tile> button;
        std::shared_ptr<Slider> slider = std::make_shared<Slider>();
        std::shared_ptr<Label> readout = makeLabel(12, FontWeight::Medium, ink::secondary(), TextAlignment::Right);
        std::string symbol;
    };

    struct HistoryRow {
        uint32_t id = 0;
        int64_t receivedMs = -1;
        std::shared_ptr<Tile> tile = Tile::create(14, {ink::subtle(), ink::hover(), ink::pressed()});
        std::shared_ptr<IconView> icon = IconView::create();
        std::shared_ptr<Label> app = makeLabel(11, FontWeight::Medium, ink::muted());
        std::shared_ptr<Label> summary = makeLabel(13, FontWeight::Semibold, ink::primary());
        std::shared_ptr<Label> body = makeLabel(12, FontWeight::Regular, ink::secondary());
        std::shared_ptr<Tile> close = Tile::button("xmark", 10, 24);
    };

    struct Ui {
        std::shared_ptr<VisualEffectView> inbox, quick;
        std::shared_ptr<Label> inboxTitle, inboxCount, emptyText;
        std::shared_ptr<View> inboxBadge;
        std::shared_ptr<ImageView> emptyIcon;
        std::shared_ptr<Tile> clearButton;
        std::shared_ptr<ScrollView> history;
        std::vector<std::unique_ptr<HistoryRow>> rows;

        std::array<TileView, kQuickTiles> tiles;
        SliderRow brightness, volume;
        std::shared_ptr<View> media, footer;
        std::shared_ptr<IconView> art;
        std::shared_ptr<ImageView> artImage;
        std::shared_ptr<Label> track, artist;
        std::shared_ptr<Tile> previous, playPause, next;
        std::string shownArt;
        std::shared_ptr<ImageView> batteryIcon;
        std::shared_ptr<Label> batteryPercent, batteryText;
    };

    ShellContext &context;
    std::unique_ptr<PanelSurface> surface;
    std::unique_ptr<Ui> ui;
    Connections connections;
    std::optional<bool> appearanceOverride;
    bool atBottom = false; // the cards stand on the surface's lower edge
    double quickHeight = 0;

    explicit Impl(ShellContext &shell) : context(shell) {
        // Only what is on screen follows its service; opening creates the surface and reads everything
        const auto follow = [this](auto &signal, void (Impl::*sync)()) {
            connections.on(signal, [this, sync] {
                if (surface && surface->isPresented()) (this->*sync)();
            });
        };
        if (auto *system = context.services.system) {
            follow(system->audioChanged, &Impl::syncSliders);
            follow(system->brightnessChanged, &Impl::syncSliders);
            follow(system->batteryChanged, &Impl::syncBattery);
            for (auto *signal : {&system->networkChanged, &system->bluetoothChanged, &system->powerProfileChanged,
                                 &system->themeChanged})
                follow(*signal, &Impl::syncTiles);
        }
        if (auto *mpris = context.services.mpris) follow(mpris->changed, &Impl::syncMedia);
        if (auto *notifications = context.services.notifications) {
            follow(notifications->changed, &Impl::syncInbox);
            follow(notifications->changed, &Impl::syncTiles); // do not disturb
        }
    }

    void ensureSurface() {
        if (surface) return;
        ui = std::make_unique<Ui>();
        auto config = wl::panels::controlCenter(kSize);
        config.keyboard = wl::KeyboardInteractivity::Exclusive;
        surface = std::make_unique<PanelSurface>(context, config, [&](View &root) {
            // The quick controls first: rows scrolled out of the inbox would pass for something drawn beneath
            // them, and the compositor only gets glass with nothing beneath
            ui->quick = add(root, makeGlass(kRadius), {0, 200, kWidth, 400});
            ui->inbox = add(root, makeGlass(kRadius), {0, 0, kWidth, kHeaderHeight + kEmptyHeight});
            buildInbox(*ui->inbox->contentView());
            buildQuick(*ui->quick->contentView());
        });
        for (const auto &card : {ui->inbox, ui->quick}) surface->host().setGlassProfile(card, wl::GlassProfile::Regular);
        surface->host().setKeyHandler([this](const wl::KeyInput &key) {
            if (!key.pressed || key.keysym != XKB_KEY_Escape || !surface->isPresented()) return false;
            surface->dismiss();
            return true;
        });
        surface->onHidden = [this] { releaseTransient(); };
        if (appearanceOverride) surface->setAppearance(*appearanceOverride);
    }

    void releaseTransient() {
        clearArt();
        for (const auto &row : ui->rows) {
            row->id = 0;
            row->receivedMs = -1;
            row->icon->show(nullptr, "");
        }
    }

    // ---- Views ----

    void buildInbox(View &card) {
        ui->inboxTitle = add(card, makeLabel(14, FontWeight::Semibold, ink::primary()), {kInset, 0, 60, kHeaderHeight});
        ui->inboxTitle->setText("알림함");
        ui->inboxTitle->setFrame({kInset, 0, std::ceil(ui->inboxTitle->sizeThatFits({200, 40}).width), kHeaderHeight});
        ui->inboxBadge = add(card, makeFill(ink::hover(), 9), {});
        ui->inboxCount = makeLabel(11, FontWeight::Semibold, ink::secondary(), TextAlignment::Center);
        ui->inboxBadge->addSubview(ui->inboxCount);
        ui->clearButton = add(card, Tile::create(14), {});
        ui->clearButton->setTitle("모두 지우기", 12, FontWeight::Medium, ink::primary());
        const double width = ui->clearButton->titleWidth() + 24;
        ui->clearButton->setFrame({kWidth - 10 - width, 9, width, 28});
        ui->clearButton->onClick = [this](bool) { context.services.notifications->clear(); };

        ui->emptyText = add(card, makeLabel(13, FontWeight::Medium, ink::muted()), {});
        ui->emptyText->setText("새 알림이 없습니다");
        const double text = std::ceil(ui->emptyText->sizeThatFits({300, 40}).width);
        const double left = std::round((kWidth - text - 26) / 2);
        ui->emptyIcon = add(card, makeSymbol(ink::muted()), {left, kHeaderHeight + 8, 18, 22});
        ui->emptyText->setFrame({left + 26, kHeaderHeight + 8, text, 22});

        ui->history = add(card, std::make_shared<ScrollView>(), {12, kHeaderHeight, kRowWidth, 0});
        ui->history->setShowsHorizontalScrollIndicator(false);
        setCorner(*ui->history, 14);
    }

    void buildQuick(View &card) {
        for (size_t i = 0; i < ui->tiles.size(); ++i) {
            TileView &view = ui->tiles[i];
            add(card, view.tile,
                {kInset + double(i % 3) * (kTileWidth + kTileGap), kInset + double(i / 3) * (kTileHeight + kTileGap),
                 kTileWidth, kTileHeight});
            add(*view.tile, view.icon, {11, 10, 24, 24});
            add(*view.tile, view.title, {12, 39, kTileWidth - 20, 17});
            add(*view.tile, view.status, {12, 56, kTileWidth - 20, 14});
            view.tile->onClick = [this, i](bool) { press(QuickTileIndex(i)); };
        }

        buildSlider(card, ui->brightness, 0, [this](double value) { context.services.system->setBrightness(value); });
        ui->brightness.button->setUserInteractionEnabled(false); // only a picture
        ui->brightness.slider->setMinimumValue(0.05f);
        buildSlider(card, ui->volume, 1, [this](double value) { context.services.system->setVolume(value); });
        ui->volume.button->onClick = [this](bool) {
            if (context.services.system) context.services.system->toggleMute();
        };

        ui->media = add(card, std::make_shared<View>(), {kInset, kMediaY, kInner, kMediaHeight});
        ui->media->setBackgroundColor(ink::subtle());
        setCorner(*ui->media, 16);
        ui->art = add(*ui->media, IconView::create(), {10, 10, 40, 40});
        ui->artImage = add(*ui->media, std::make_shared<ImageView>(), {10, 10, 40, 40});
        ui->artImage->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
        ui->artImage->setClipsToBounds(true);
        ui->artImage->setUserInteractionEnabled(false);
        setCorner(*ui->artImage, 10);
        constexpr double controls = 3 * 32 + 8;
        ui->track = add(*ui->media, makeLabel(13, FontWeight::Semibold, ink::primary()), {60, 12, kInner - 60 - controls - 12, 18});
        ui->artist = add(*ui->media, makeLabel(11.5, FontWeight::Regular, ink::muted()), {60, 31, kInner - 60 - controls - 12, 16});
        const auto button = [&](const char *name, int index, bool (os_services::MprisService::*action)(const std::string &)) {
            auto tile = add(*ui->media, Tile::button(name, 14, 32), {kInner - 10 - (3 - index) * 34.0 + 2, 14, 32, 32});
            tile->onClick = [this, action](bool) { (context.services.mpris->*action)({}); };
            return tile;
        };
        ui->previous = button("backward.fill", 0, &os_services::MprisService::previous);
        ui->playPause = button("play.fill", 1, &os_services::MprisService::playPause);
        ui->next = button("forward.fill", 2, &os_services::MprisService::next);

        ui->footer = add(card, std::make_shared<View>(), {0, 0, kWidth, kFooterHeight});
        add(*ui->footer, makeFill(ink::hairline()), {kInset, 0, kInner, 1});
        ui->batteryIcon = add(*ui->footer, makeSymbol(ink::primary()), {kInset, 12, 28, 24});
        ui->batteryPercent = add(*ui->footer, makeLabel(13, FontWeight::Semibold, ink::primary()), {kInset + 35, 14, 44, 20});
        ui->batteryText = add(*ui->footer, makeLabel(12, FontWeight::Regular, ink::muted()), {});
        const auto footerButton = [&](const char *name, double right, std::function<void()> action) {
            auto tile = add(*ui->footer, Tile::button(name, 16, 34), {kWidth - right - 34, 7, 34, 34});
            tile->onClick = [this, action = std::move(action)](bool) { leaveFor(action); };
        };
        footerButton("power", 12, [this] {
            if (context.actions.togglePanel) context.actions.togglePanel(PanelId::SessionMenu);
        });
        footerButton("gearshape", 12 + 38, [this] {
            if (context.actions.openSettings) context.actions.openSettings();
        });
    }

    void buildSlider(View &card, SliderRow &row, int index, std::function<void(double)> changed) {
        const double y = kSlidersY + index * kSliderHeight;
        row.button = add(card, Tile::create(16), {kInset - 4, y + (kSliderHeight - 32) / 2, 32, 32});
        // Room at both ends for the lens, which is wider than the thumb
        add(card, row.slider, {kInset + 38, y, kInner - 38 - 50, kSliderHeight});
        // The held droplet is drawn above everything in the window by default, which would count as drawing
        // beneath both cards: they would lose the compositor's glass for as long as the slider is held.
        row.slider->liquidLensView()->setLiftedContainerView(card.shared_from_this());
        row.slider->setMinimumTrackTintColor(ink::accent());
        row.slider->setMaximumTrackTintColor(ink::pressed());
        add(card, row.readout, {kWidth - kInset - 46, y, 46, kSliderHeight});
        row.slider->addAction([this, &row, changed = std::move(changed)](const std::shared_ptr<Control> &) {
            if (!context.services.system) return;
            row.readout->setText(percent(row.slider->value()));
            changed(row.slider->value());
        }, ControlEvent::ValueChanged);
    }

    // ---- State ----

    void syncAll() {
        syncTiles();
        syncSliders();
        syncBattery();
        syncMedia();
        syncInbox();
    }

    void syncTiles() {
        const auto *system = context.services.system;
        const auto *notifications = context.services.notifications;
        static const os_services::NetworkState noNetwork;
        static const os_services::BluetoothState noBluetooth;
        static const os_services::PowerProfileState noProfile;
        const auto next = quickTiles(
            system ? system->network() : noNetwork, system ? system->bluetooth() : noBluetooth,
            notifications && notifications->dnd(), context.isLight(), system ? system->powerProfile() : noProfile
        );
        for (size_t i = 0; i < ui->tiles.size(); ++i) {
            TileView &view = ui->tiles[i];
            const QuickTile &tile = next[i];
            if (view.shown == tile) continue;
            view.shown = tile;
            view.icon->setImage(symbol(tile.symbol, 18, ImageSymbolWeight::Semibold));
            view.icon->setTintColor(tile.active ? ink::white() : ink::primary());
            view.title->setText(tile.title);
            view.title->setTextColor(tile.active ? ink::white() : ink::primary());
            view.status->setText(tile.status);
            view.status->setTextColor(tile.active ? ink::white() : ink::muted());
            view.tile->setColors(tile.active ? Tile::Colors{ink::accent(), ink::accentHover(), ink::accentHover()}
                                             : Tile::Colors{ink::subtle(), ink::hover(), ink::pressed()});
            view.tile->setEnabled(tile.enabled);
        }
    }

    void press(QuickTileIndex tile) {
        auto *system = context.services.system;
        auto *notifications = context.services.notifications;
        if (tile == TileSettings) {
            leaveFor([this] {
                if (context.actions.openSettings) context.actions.openSettings();
            });
        } else if (tile == TileDnd) {
            if (notifications) notifications->setDnd(!notifications->dnd());
        } else if (system) {
            if (tile == TileWifi) system->setWifiEnabled(!system->network().wifiEnabled);
            else if (tile == TileBluetooth) system->setBluetoothEnabled(!system->bluetooth().powered);
            else if (tile == TileTheme) system->toggleTheme();
            else system->setPowerProfile(nextPowerProfile(system->powerProfile()));
        }
    }

    void syncSliders() {
        const auto *system = context.services.system;
        const auto show = [&](SliderRow &row, bool available, double value, bool muted, const char *name) {
            // The user's finger knows better than the last reading
            if (!row.slider->isTracking()) row.slider->setValue(float(value));
            row.slider->setEnabled(available);
            row.slider->setAlpha(muted ? 0.55 : 1);
            row.readout->setText(!available ? "–" : muted ? "음소거" : percent(row.slider->isTracking() ? row.slider->value() : value));
            if (row.symbol != name) {
                row.symbol = name;
                row.button->setSymbol(name, 16, ink::primary());
            }
        };
        const auto light = system ? system->brightness() : os_services::BrightnessState{};
        const auto sound = system ? system->audio() : os_services::AudioState{};
        show(ui->brightness, light.available, light.value, false, light.value < 0.5 ? "sun.min.fill" : "sun.max.fill");
        show(ui->volume, sound.available, std::min(sound.volume, 1.0), sound.muted, volumeSymbol(sound.volume, sound.muted));
        ui->volume.button->setEnabled(sound.available);
    }

    void syncBattery() {
        const auto battery = context.services.system ? context.services.system->battery() : os_services::BatteryState{};
        for (const auto &view : std::initializer_list<std::shared_ptr<View>>{ui->batteryIcon, ui->batteryPercent, ui->batteryText})
            view->setHidden(!battery.available);
        if (!battery.available) return;
        ui->batteryIcon->setImage(symbol(batterySymbol(battery), 17));
        const bool low = !battery.charging() && !battery.onAcPower && battery.percent <= 20;
        ui->batteryIcon->setTintColor(battery.charging() ? ink::green() : low ? ink::red() : ink::primary());
        ui->batteryPercent->setText(std::to_string(battery.percent) + "%");
        const double width = std::ceil(ui->batteryPercent->sizeThatFits({100, 20}).width);
        ui->batteryPercent->setFrame({kInset + 35, 14, width, 20});
        const double x = kInset + 35 + width + 8;
        ui->batteryText->setText(batteryDetail(battery));
        ui->batteryText->setFrame({x, 14, kWidth - 12 - 38 - 34 - 6 - x, 20});
    }

    void syncMedia() {
        const auto *player = context.services.mpris ? context.services.mpris->active() : nullptr;
        ui->media->setHidden(!player);
        if (player) {
            ui->track->setText(oneLine(player->title.empty() ? player->identity : player->title));
            ui->artist->setText(oneLine(!player->artist.empty() ? player->artist
                                        : player->title.empty() ? "재생 중인 곡 정보 없음"
                                                                : player->identity));
            ui->playPause->setSymbol(player->playing() ? "pause.fill" : "play.fill", 15, ink::primary());
            ui->playPause->setEnabled(player->playing() ? player->canPause : player->canPlay);
            ui->previous->setEnabled(player->canGoPrevious);
            ui->next->setEnabled(player->canGoNext);
            showArt(player->artUrl);
        } else {
            clearArt();
        }
        const double footerY = player ? kMediaY + kMediaHeight + 12 : kMediaY + 4;
        quickHeight = footerY + kFooterHeight;
        ui->footer->setFrame({0, footerY, kWidth, kFooterHeight});
        layoutCards();
    }

    void clearArt() {
        ui->shownArt.clear();
        ui->artImage->setImage(nullptr);
        ui->artImage->setHidden(true);
        ui->art->setHidden(false);
    }

    void showArt(const std::string &url) {
        if (url == ui->shownArt && !url.empty()) return;
        ui->shownArt = url;
        // Covers on the web stay a note: a shell panel makes no requests of its own
        const std::string path = localPath(url);
        std::error_code error;
        const bool exists = !path.empty() && std::filesystem::is_regular_file(path, error);
        const auto image = exists ? Image::fromFile(path) : nullptr;
        ui->artImage->setImage(image);
        ui->artImage->setHidden(!image);
        ui->art->setHidden(image != nullptr);
        ui->art->showSymbol("music.note", 17, ink::secondary(), ink::hover());
    }

    void syncInbox() {
        auto *service = context.services.notifications;
        static const std::vector<Notification> none;
        const auto &items = service ? service->history() : none;
        while (ui->rows.size() < items.size()) ui->rows.push_back(makeRow(ui->rows.size()));
        for (size_t i = 0; i < ui->rows.size(); ++i) {
            ui->rows[i]->tile->setHidden(i >= items.size());
            if (i < items.size()) showRow(*ui->rows[i], items[i]);
        }
        const bool empty = items.empty();
        ui->emptyIcon->setImage(symbol(service && service->dnd() ? "bell.slash" : "bell", 15));
        ui->emptyIcon->setHidden(!empty);
        ui->emptyText->setHidden(!empty);
        ui->clearButton->setHidden(empty);
        ui->inboxBadge->setHidden(empty);
        ui->history->setHidden(empty);
        ui->inboxCount->setText(std::to_string(items.size()));
        const double width = std::max(18.0, std::ceil(ui->inboxCount->sizeThatFits({60, 18}).width) + 11);
        const auto title = ui->inboxTitle->layer()->bounds().size.width;
        ui->inboxBadge->setFrame({kInset + title + 8, (kHeaderHeight - 18) / 2, width, 18});
        ui->inboxCount->setFrame({0, 0, width, 18});
        ui->history->setContentSize({kRowWidth, std::max(0.0, double(items.size()) * (kRowHeight + kRowGap) - kRowGap)});
        layoutCards();
    }

    std::unique_ptr<HistoryRow> makeRow(size_t index) {
        auto row = std::make_unique<HistoryRow>();
        HistoryRow *view = row.get();
        add(*ui->history, row->tile, {0, double(index) * (kRowHeight + kRowGap), kRowWidth, kRowHeight});
        add(*row->tile, row->icon, {12, (kRowHeight - 32) / 2, 32, 32});
        for (const auto &label : {row->app, row->summary, row->body}) row->tile->addSubview(label);
        add(*row->tile, row->close, {kRowWidth - 24 - 6, 6, 24, 24});
        row->close->setSymbol("xmark", 10, ink::secondary());
        row->close->onClick = [this, view](bool) { context.services.notifications->remove(view->id); };
        row->tile->onClick = [this, view](bool secondary) {
            auto *service = context.services.notifications;
            const auto found = std::ranges::find(service->history(), view->id, &Notification::id);
            if (secondary || found == service->history().end() || !found->hasDefaultAction || found->closed) return;
            service->invokeAction(view->id);
            surface->dismiss();
        };
        return row;
    }

    void showRow(HistoryRow &row, const Notification &notification) {
        const std::string app = notification.appName.empty() ? "알림" : notification.appName;
        row.app->setText(app + " · " + ago(notification.receivedMs, wallClockMs()));
        const std::string summary = oneLine(notification.summary), body = oneLine(notification.body);
        row.summary->setText(summary);
        row.body->setText(body);
        const double x = 56, width = kRowWidth - x - 14;
        const double top = summary.empty() || body.empty() ? 16 : 7;
        row.app->setFrame({x, top, width - 24, 14});
        row.summary->setFrame({x, top + 16, width, 18});
        row.body->setFrame({x, top + (summary.empty() ? 16 : 34), width, 17});
        if (row.id == notification.id && row.receivedMs == notification.receivedMs) return;
        row.id = notification.id;
        row.receivedMs = notification.receivedMs;
        std::shared_ptr<const Image> image;
        if (auto *apps = context.services.apps) {
            const double scale = surface->displayScale();
            const auto icon =
                os_services::NotificationService::icon(notification, int(std::lround(32 * scale)), apps->icons());
            image = icon ? imageFromRgba(*icon, scale) : nullptr;
        }
        row.icon->show(std::move(image), app);
    }

    // The inbox takes what the quick controls leave, and no more than it needs.
    void layoutCards() {
        if (quickHeight == 0) return;
        const double content = ui->history->contentSize().height;
        const double room = kSize.height - kGap - quickHeight;
        const double inboxHeight =
            content > 0 ? std::min(kHeaderHeight + content + 12, room) : kHeaderHeight + kEmptyHeight - 10;
        const double top = atBottom ? kSize.height - quickHeight - kGap - inboxHeight : 0;
        const ipr::Rect inboxFrame{0, top, kWidth, inboxHeight};
        const ipr::Rect quickFrame{0, top + inboxHeight + kGap, kWidth, quickHeight};
        ui->history->setFrame({12, kHeaderHeight, kRowWidth, std::max(0.0, inboxHeight - kHeaderHeight - 12)});
        const double limit = std::max(0.0, content - ui->history->bounds().size.height);
        if (ui->history->contentOffset().y > limit) ui->history->setContentOffset({0, limit});
        const auto apply = [&] {
            ui->inbox->setFrame(inboxFrame);
            ui->quick->setFrame(quickFrame);
        };
        if (surface->isPresented()) View::animateSpring(0.28, 0, 0, 0, {}, apply);
        else View::performWithoutAnimation(apply);
        const auto rect = [](const ipr::Rect &frame) {
            return wl::Rect{frame.origin.x, frame.origin.y, frame.size.width, frame.size.height};
        };
        surface->setInputRegion(std::vector<wl::Rect>{rect(inboxFrame), rect(quickFrame)});
    }

    void leaveFor(const std::function<void()> &action) {
        if (!surface || !surface->isPresented()) return;
        surface->dismiss();
        action();
    }

    void open() {
        ensureSurface();
        if (surface->isPresented()) return;
        auto config = wl::panels::controlCenter(kSize);
        config.keyboard = wl::KeyboardInteractivity::Exclusive;
        auto *system = context.services.system;
        if (system) config = besideBar(config, system->barPrefs(), false);
        atBottom = config.anchors & wl::AnchorBottom;
        surface->setConfig(config);
        ui->history->setContentOffset({0, 0});
        syncAll();
        surface->present();
        if (system) system->refresh();
    }
};

ControlCenterPanel::ControlCenterPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
ControlCenterPanel::~ControlCenterPanel() = default;

void ControlCenterPanel::open() {
    if (impl_) impl_->open();
}
void ControlCenterPanel::close() {
    if (impl_ && impl_->surface) impl_->surface->dismiss();
}
void ControlCenterPanel::toggle() { isVisible() ? close() : open(); }
void ControlCenterPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->appearanceOverride = lightMode;
    if (impl_->surface) impl_->surface->setAppearance(lightMode);
}
void ControlCenterPanel::setVisible(bool visible) { visible ? open() : close(); }
bool ControlCenterPanel::isVisible() const { return impl_ && impl_->surface && impl_->surface->isPresented(); }
void ControlCenterPanel::shutdown() { impl_.reset(); }
LinuxHost *ControlCenterPanel::host() const { return impl_ && impl_->surface ? &impl_->surface->host() : nullptr; }

} // namespace os_shell
