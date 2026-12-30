// The window: paper, one pane of glass with the sections, and the section that is open.
#pragma once
#include "Controls.h"
#include "Model.h"
#include "UiUi/Controllers/AlertController/AlertController.h"
#include "UiUi/Controllers/SplitViewController/SplitViewController.h"
#include "UiUiLinux/UiUiLinuxHost.h"
#include <array>

namespace settings {
class Page;
class Sidebar;
class Sheet;
class LumenIdStudio;

class SettingsView final : public uiui::SplitViewController {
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
    void layoutWindowButtons();
    void startScan(LumenIdScan::Kind kind, std::string label);
    void ask(std::string question, std::string verb, Action apply);
    void pickBrightness();
    void closeOverlays();
    void toggleMaximize();

    Model &model_;
    uiui::LinuxHost *host_ = nullptr;
    Section current_ = Section::Display;
    std::shared_ptr<Sidebar> rail_;
    std::shared_ptr<Page> page_;
    std::shared_ptr<LumenIdStudio> studio_;
    std::shared_ptr<Sheet> brightness_;
    std::shared_ptr<uiui::AlertController> question_;
    std::string scanLabel_;
    Action close_;
    std::shared_ptr<uiui::ImageView> paper_;
    ipr::Size paperSize_;
    bool paperDark_ = false;
    std::array<std::shared_ptr<PressButton>, 3> windowButtons_; // minimize, maximize, close
    Node drag_;
};
} // namespace settings
