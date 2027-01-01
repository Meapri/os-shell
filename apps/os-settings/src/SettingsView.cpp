#include "SettingsView.h"
#include "Cards.h"
#include "Pages.h"
#include "Sheets.h"
#include "UiUi/Application/Window.h"
#include "UiUi/Events/Touch.h"
#include <xkbcommon/xkbcommon-keysyms.h>
#include <algorithm>
#include <cmath>

namespace settings {
using namespace uiui;

namespace {
// The page starts under one line, 54 high. Its name stands where the headings of the cards stand.
// Window buttons match the exact Adwaita / GTK4 / Dolphin / titlebar.hpp metrics (24pt circle, 37pt pitch, 12pt margin, 38pt header).
constexpr double kSide = 192, kTop = 54, kTitle = kSide + 32;
constexpr double kWinButton = 24, kWinPitch = 37, kWinMargin = 12, kWinY = 7;

// The empty part of the top moves the window.
class TitleDrag final : public View {
    public:
    explicit TitleDrag(std::function<void(bool)> move) : move_(std::move(move)) {}
    void touchesBegan(const Touches &touches, const Event &) override {
        if (!touches.empty()) move_(touches.front()->tapCount() == 2);
    }

    private:
    std::function<void(bool)> move_;
};

std::shared_ptr<Label> heading(const Node &parent, const Type &type) {
    auto label = std::make_shared<Label>();
    label->setFont(font(type));
    label->setNumberOfLines(1);
    label->setUserInteractionEnabled(false);
    parent->addSubview(label);
    return label;
}
} // namespace

std::shared_ptr<SettingsView> SettingsView::create(Model &model, Section section) {
    auto root = std::make_shared<SettingsView>(model);
    TraitCollection traits;
    traits.horizontalSizeClass = UserInterfaceSizeClass::Regular;
    traits.verticalSizeClass = UserInterfaceSizeClass::Regular;
    root->setTraitOverrides(traits);
    root->current_ = section;
    for (auto &button : root->windowButtons_) button = std::make_shared<PressButton>();
    root->page_ = root->makePage(section);
    return root;
}

std::shared_ptr<Page> SettingsView::makePage(Section section) {
    Page::Host host;
    host.scan = [this](auto kind, auto label) { startScan(kind, std::move(label)); };
    host.ask = [this](auto question, auto verb, auto apply) { ask(std::move(question), std::move(verb), std::move(apply)); };
    host.pickBrightness = [this] { pickBrightness(); };
    return std::make_shared<Page>(model_, section, std::move(host));
}

void SettingsView::viewDidLoad() {
    const auto move = [this](bool twice) {
        if (twice) toggleMaximize();
        else if (host_) host_->surface().startMove();
    };
    side_ = std::make_shared<View>();
    view()->addSubview(side_);
    sideDrag_ = std::make_shared<TitleDrag>(move);
    side_->addSubview(sideDrag_);
    name_ = heading(side_, type::side);
    name_->setText("설정");
    sections_ = SectionList::create([this](Section next) { show(next); });
    side_->addSubview(sections_->view());
    rule_ = std::make_shared<View>();
    rule_->setUserInteractionEnabled(false);
    side_->addSubview(rule_);

    drag_ = std::make_shared<TitleDrag>(move);
    view()->addSubview(drag_);
    title_ = heading(view(), type::title);
    summary_ = heading(view(), type::label);
    for (const auto &button : windowButtons_) view()->addSubview(button);
    showPage();
}

void SettingsView::attach(LinuxHost &host, Action close) {
    host_ = &host;
    close_ = std::move(close);
    // Hyprland does nothing with a window's own request to be minimized
    const std::array<Action, 3> actions{[this] { if (!model_.minimizeWindow() && host_) host_->surface().minimize(); },
                                        [this] { toggleMaximize(); }, [this] { if (close_) close_(); }};
    for (size_t i = 0; i < 3; ++i)
        windowButtons_[i]->setAction([action = actions[i]](const auto &) { action(); });
    refresh();
}

void SettingsView::viewWillLayoutSubviews() {
    const bool dark = model_.dark();
    const auto size = view()->bounds().size;
    const double scale = std::max(1., traitCollection().displayScale);
    const bool themeChanged = !chromeLaidOut_ || chromeDark_ != dark;
    const bool geomChanged = !chromeLaidOut_ || chromeSize_ != size || chromeScale_ != scale;
    if (themeChanged || geomChanged) {
        const Theme t(dark);
        const double hair = 1 / scale;
        if (themeChanged) {
            // Everything the SDK would draw in its blue is drawn in ink
            view()->setTintColor(t.ink);
            view()->setBackgroundColor(t.canvas);
            side_->setBackgroundColor(t.side);
            rule_->setBackgroundColor(t.rule);
            sections_->setTheme(t);
        }
        if (geomChanged) {
            side_->setFrame({0, 0, kSide, size.height});
            rule_->setFrame({kSide - hair, 0, hair, size.height});
            sideDrag_->setFrame({0, 0, kSide, kTop});
            sections_->view()->setFrame({0, kTop, kSide - hair, std::max(0., size.height - kTop)});
        }
        chromeLaidOut_ = true;
        chromeDark_ = dark;
        chromeSize_ = size;
        chromeScale_ = scale;
    }
    if (geomChanged || chromePage_ != page_.get()) {
        chromePage_ = page_.get();
        page_->view()->setFrame({kSide, kTop, std::max(0., size.width - kSide), std::max(0., size.height - kTop)});
    }
    layoutHeader();
}

void SettingsView::layoutHeader() {
    const bool dark = model_.dark();
    const double width = view()->bounds().size.width;
    const double scale = std::max(1., traitCollection().displayScale);
    // Match GTK4, Dolphin, and window-buttons.so exactly: 24pt circular buttons, 37pt pitch, 12pt from edge, centered in 38pt top strip.
    const bool left = model_.barPrefs().windowControlsCorner == "left";
    const bool maximized = model_.windowMaximized();
    const std::string title = infoOf(current_).title;
    const std::string summary = page_->summary();

    const bool buttonsDirty = !headerLaidOut_ || headerWidth_ != width || headerScale_ != scale ||
                              headerDark_ != dark || headerLeft_ != left || headerMax_ != maximized;
    const bool nameDirty = !headerLaidOut_ || headerDark_ != dark || headerLeft_ != left;
    const bool titleDirty = !headerLaidOut_ || headerWidth_ != width || headerDark_ != dark ||
                            headerLeft_ != left || headerTitle_ != title || headerSummary_ != summary;
    if (!buttonsDirty && !nameDirty && !titleDirty) return;

    const Theme t(dark);
    if (buttonsDirty) {
        const std::array<WindowGlyph, 3> glyphs{
            WindowGlyph::Minimize,
            maximized ? WindowGlyph::Restore : WindowGlyph::Maximize,
            WindowGlyph::Close,
        };
        const Color fg = Color::withWhite(t.dark ? 1.f : 0.f);
        const Color rest = fg.withAlphaComponent(0.10f);
        const Color hover = fg.withAlphaComponent(0.15f);
        const Color press = fg.withAlphaComponent(0.30f);
        const auto centerX = [&](size_t i) {
            // i: 0=minimize, 1=maximize, 2=close
            const int fromClose = i == 2 ? 0 : i == 1 ? 1 : 2;
            const double x = kWinMargin + kWinButton / 2 + fromClose * kWinPitch;
            return left ? x : width - x;
        };
        for (size_t i = 0; i < 3; ++i) {
            const auto &button = windowButtons_[i];
            const ipr::Rect frame{centerX(i) - kWinButton / 2, kWinY, kWinButton, kWinButton};
            if (frameOf(*button) != frame) button->setFrame(frame);
            round(button, kWinButton / 2);
            button->setContent("", type::label, t.ink, windowGlyph(glyphs[i], scale));
            button->setFills(rest, hover, press);
        }
    }
    if (nameDirty) {
        if (!headerLaidOut_) name_->setFrame({24, 17, kSide - 48, type::side.line});
        name_->setTextAlignment(left ? TextAlignment::Right : TextAlignment::Left);
        name_->setTextColor(t.ink);
    }
    if (titleDirty) {
        const double block = kWinMargin + kWinButton + 2 * kWinPitch + 12;
        const double end = left ? width - 24 : width - block;
        if (!headerLaidOut_ || headerTitle_ != title) {
            headerTitleWidth_ = textWidth(title, type::title);
            title_->setText(title);
            title_->setFrame({kTitle, 14, headerTitleWidth_, type::title.line});
        }
        if (!headerLaidOut_ || headerDark_ != dark) {
            title_->setTextColor(t.ink);
            summary_->setTextColor(t.sub);
        }
        const double x = kTitle + headerTitleWidth_ + 12;
        if (!headerLaidOut_ || headerSummary_ != summary) summary_->setText(summary);
        summary_->setFrame({x, 21, std::max(0., end - x), type::label.line});
        drag_->setFrame({kSide, 0, std::max(0., end - kSide), kTop});
    }
    headerLaidOut_ = true;
    headerDark_ = dark;
    headerLeft_ = left;
    headerMax_ = maximized;
    headerWidth_ = width;
    headerScale_ = scale;
    headerTitle_ = title;
    headerSummary_ = summary;
}

void SettingsView::showPage() {
    addChild(page_);
    view()->addSubview(page_->view());
    page_->didMoveToParent(self());
    sections_->select(current_, bool(view()->window()));
    view()->setNeedsLayout();
}

void SettingsView::toggleMaximize() {
    if (host_) host_->surface().setMaximized(!host_->surface().isMaximized());
}

void SettingsView::show(Section section) {
    closeOverlays();
    if (current_ == section) return;
    page_->hide();
    if (isViewLoaded()) {
        page_->willMoveToParent(nullptr);
        page_->view()->removeFromSuperview();
        page_->removeFromParent();
    }
    current_ = section;
    model_.enter(section);
    page_ = makePage(section);
    if (isViewLoaded()) showPage();
}

void SettingsView::refresh() {
    const bool dark = model_.dark();
    if (host_ && lastAppearanceDark_ != dark) {
        lastAppearanceDark_ = dark;
        host_->setAppearance(dark ? UserInterfaceStyle::Dark : UserInterfaceStyle::Light);
    }
    if (isViewLoaded()) view()->setNeedsLayout();
    page_->refresh();
    if (question_ && question_->isViewLoaded()) question_->view()->setNeedsLayout();
    if (studio_ && studio_->isViewLoaded()) studio_->view()->setNeedsLayout();
    if (brightness_ && brightness_->isViewLoaded()) brightness_->view()->setNeedsLayout();
}

// ---- Over the window ----

void SettingsView::startScan(LumenIdScan::Kind kind, std::string label) {
    scanLabel_ = std::move(label);
    model_.startScan(kind, scanLabel_);
    updateScan();
}

void SettingsView::updateScan() {
    if (!model_.scan.open()) {
        if (!studio_) return;
        studio_->stop();
        if (studio_->isBeingPresented() || studio_->isBeingDismissed()) return;
        studio_->dismiss(true, [weak = std::weak_ptr(self())](bool) {
            if (auto owner = weak.lock()) {
                owner->studio_.reset();
                if (owner->model_.scan.open()) owner->updateScan();
            }
        });
        return;
    }
    if (!studio_) {
        studio_ = std::make_shared<LumenIdStudio>(model_, [this] { model_.startScan(model_.scan.kind, scanLabel_); },
                                                  [this] { model_.closeScan(); });
        studio_->configure(LumenIdStudio::kSize);
        present(studio_, true, [weak = std::weak_ptr(self())](bool completed) {
            if (auto owner = weak.lock(); owner && completed && !owner->model_.scan.open()) owner->updateScan();
        });
    }
    if (!studio_->isBeingDismissed()) studio_->refresh();
}

void SettingsView::ask(std::string question, std::string verb, Action apply) {
    if (question_ || presentedViewController()) return;
    auto sheet = std::make_shared<QuestionSheet>(model_, std::move(question), std::move(verb), std::move(apply),
                                                 [this] { closeOverlays(); });
    question_ = sheet;
    sheet->configure(sheet->size());
    present(sheet);
}

void SettingsView::pickBrightness() {
    if (brightness_ || presentedViewController()) return;
    brightness_ = std::make_shared<BrightnessSheet>(model_, [this] { closeOverlays(); });
    brightness_->configure(BrightnessSheet::kSize);
    present(brightness_);
}

void SettingsView::closeOverlays() {
    if (model_.scan.open()) model_.closeScan();
    if (brightness_ && !brightness_->isBeingDismissed())
        brightness_->dismiss(true, [weak = std::weak_ptr(self())](bool) {
            if (auto owner = weak.lock()) owner->brightness_.reset();
        });
    if (question_ && !question_->isBeingDismissed())
        question_->dismiss(true, [weak = std::weak_ptr(self())](bool) {
            if (auto owner = weak.lock()) owner->question_.reset();
        });
}

void SettingsView::printTargets() const {
    if (!host_) return;
    const auto &window = host_->contentWindow();
    if (question_) return question_->printTargets(window);
    if (studio_ && model_.scan.open()) return studio_->printTargets(window);
    if (brightness_) return brightness_->printTargets(window);
    Targets own;
    own.add("minimize", windowButtons_[0]);
    own.add("maximize", windowButtons_[1]);
    own.add("close", windowButtons_[2]);
    for (const auto &entry : kList)
        if (const auto cell = sections_->cellOf(entry.section)) own.add("section/" + std::string(infoOf(entry.section).id), cell);
    own.print(window);
    page_->printTargets(window);
}

bool SettingsView::handleKey(const wayland::KeyInput &key) {
    if (!key.pressed) return false;
    const auto code = key.keysym;
    const bool overlay = studio_ || brightness_ || question_;
    if ((key.modifiers & wayland::ModifierControl) && (code == XKB_KEY_w || code == XKB_KEY_W)) {
        if (close_) close_();
        return true;
    }
    if (code == XKB_KEY_Escape) {
        if (overlay) closeOverlays();
        else if (close_) close_();
        return true;
    }
    // A question is answered by its safe side unless a verb is chosen
    if (question_) {
        if (code == XKB_KEY_Return || code == XKB_KEY_KP_Enter) closeOverlays();
        return true;
    }
    const auto sheet = studio_ ? std::static_pointer_cast<Sheet>(studio_) : brightness_;
    if (code == XKB_KEY_Tab || code == XKB_KEY_ISO_Left_Tab) {
        const int step = code == XKB_KEY_ISO_Left_Tab || (key.modifiers & wayland::ModifierShift) ? -1 : 1;
        if (sheet) sheet->moveFocus(step);
        else page_->moveFocus(step);
        return true;
    }
    std::optional<Form::Key> use;
    if (code == XKB_KEY_space || code == XKB_KEY_Return || code == XKB_KEY_KP_Enter) use = Form::Key::Press;
    if (code == XKB_KEY_Left) use = Form::Key::Less;
    if (code == XKB_KEY_Right) use = Form::Key::More;
    if (use) return (sheet ? sheet->useFocus(*use) : page_->useFocus(*use)) || overlay;
    if (overlay) return true;
    if (code == XKB_KEY_Up || code == XKB_KEY_Down) {
        show(sectionAfter(current_, code == XKB_KEY_Up ? -1 : 1));
        return true;
    }
    if (code == XKB_KEY_Page_Down || code == XKB_KEY_Page_Up || code == XKB_KEY_Home || code == XKB_KEY_End) {
        page_->scrollBy(code == XKB_KEY_Page_Down ? 320 : code == XKB_KEY_Page_Up ? -320 :
                        code == XKB_KEY_Home ? -1.e6 : 1.e6);
        return true;
    }
    return false;
}
} // namespace settings
