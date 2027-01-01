// The window: the sections at the left, the name of the open one over its page, and the window's own buttons.
#pragma once
#include "Controls.h"
#include "Model.h"
#include "UiUiLinux/UiUiLinuxHost.h"
#include <array>

namespace settings {
class Page;
class SectionList;
class Sheet;
class LumenIdStudio;

class SettingsView final : public uiui::ViewController {
    public:
    static std::shared_ptr<SettingsView> create(Model &model, Section section);
    explicit SettingsView(Model &model) : model_(model) {}
    void attach(uiui::LinuxHost &host, Action close);
    void show(Section section);
    Section current() const { return current_; }
    void refresh();
    void updateScan();
    void printTargets() const;
    bool handleKey(const uiui::wayland::KeyInput &event);

    private:
    std::shared_ptr<Page> makePage(Section section);
    std::shared_ptr<SettingsView> self() { return std::static_pointer_cast<SettingsView>(shared_from_this()); }
    void viewDidLoad() override;
    void viewWillLayoutSubviews() override;
    void layoutHeader();
    void showPage();
    void startScan(LumenIdScan::Kind kind, std::string label);
    void ask(std::string question, std::string verb, Action apply);
    void pickBrightness();
    void closeOverlays();
    void toggleMaximize();

    Model &model_;
    uiui::LinuxHost *host_ = nullptr;
    Section current_ = Section::Display;
    std::shared_ptr<SectionList> sections_;
    std::shared_ptr<Page> page_;
    std::shared_ptr<LumenIdStudio> studio_;
    std::shared_ptr<Sheet> brightness_, question_;
    std::string scanLabel_;
    Action close_;
    Node side_, rule_, sideDrag_, drag_; // the empty parts of the top move the window
    std::shared_ptr<Label> name_, title_, summary_;
    std::array<std::shared_ptr<PressButton>, 3> windowButtons_; // minimize, maximize, close
    std::optional<bool> lastAppearanceDark_;
    bool chromeLaidOut_ = false, chromeDark_ = false;
    ipr::Size chromeSize_{};
    double chromeScale_ = 0;
    const Page *chromePage_ = nullptr;
    bool headerLaidOut_ = false, headerDark_ = false, headerLeft_ = false, headerMax_ = false;
    double headerWidth_ = 0, headerScale_ = 0, headerTitleWidth_ = 0;
    std::string headerTitle_, headerSummary_;
};
} // namespace settings
