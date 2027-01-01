// One section of the settings, as cards on the SDK's own list.
#pragma once
#include "Cards.h"
#include "Controls.h"
#include "Model.h"
#include "UiUi/Controllers/ViewController.h"

namespace settings {
class Page final : public uiui::ViewController {
    public:
    // What a page asks of the window it is in
    struct Host {
        std::function<void(LumenIdScan::Kind, std::string)> scan;
        // A question, the verb that answers it, and what that does
        std::function<void(std::string, std::string, Action)> ask;
        Action pickBrightness;
    };
    Page(Model &model, Section section, Host host);
    ~Page() override;
    void refresh();
    void hide() { form_.stopIndicators(); }
    void scrollBy(double points);
    void moveFocus(int step);
    bool useFocus(Form::Key key) { return form_.useFocus(key); }
    void printTargets(const Node &window) const;
    // How things are, in a few words, for the line with the page's name
    std::string summary() const;

    private:
    void viewDidLoad() override;
    void viewWillLayoutSubviews() override;
    void catchUp();
    void display();
    void windows();
    void network();
    void bluetooth();
    void codecs(const std::string &device, const BluetoothSound &sound);
    void sound();
    void trackpad();
    void keyboard();
    void lumen();
    void battery();
    void agent();
    void about();

    // Rows of the card that group() began
    void switchRow(const char *icon, const std::string &name, const std::string &caption, std::optional<bool> on,
                   std::function<void(bool)> change, bool enabled = true, const std::string &target = {});
    void segmentRow(const char *icon, const std::string &name, const std::string &caption, double width,
                    const std::vector<Choice> &choices, const std::string &value,
                    std::function<void(const std::string &)> change, bool enabled = true, const std::string &target = {});
    void buttonRow(const Row &row, const std::string &target, const std::string &title, Action action);
    void valueRow(const char *icon, const std::string &name, const std::string &value);
    // A heading with a button at its end
    Node groupWithButton(const std::string &title, const std::string &target, const std::string &button, Action action);
    void note(const std::string &message, bool warning = false);

    // Asks a second time in the same place, for four seconds
    void confirm(std::string key, Action apply);
    // As wide as wanted, as long as the text beside it keeps `text`
    double room(double wanted, double text) const { return std::min(wanted, inner_ - kIconColumn - kIconGap - 8 - text); }

    Model &model_;
    Section section_;
    Host host_;
    std::string pending_;
    size_t confirmation_ = 0;
    os_services::Reactor::Id confirmTimer_ = 0;
    Form form_;
    std::shared_ptr<Cards> cards_;
    double inner_ = 0; // of a card, between its margins
    bool catchingUp_ = false; // rows wait for the finger to go up
};
} // namespace settings
