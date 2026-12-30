// One section of the settings, set directly on the paper.
#pragma once
#include "Controls.h"
#include "Model.h"
#include "UiUi/Controllers/ViewController.h"
#include "UiUi/Views/ScrollView/ScrollView.h"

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
    void refresh();
    void hide() { form_.stopIndicators(); }
    void scrollBy(double points);
    void moveFocus(int step);
    bool useFocus(Form::Key key) { return form_.useFocus(key); }
    void printTargets(const Node &window) const { form_.targets.print(window); }
    // From the edge of the reading column to its text
    static double marginFor(double column) { return column < 520 ? 24 : 32; }

    private:
    void viewDidLoad() override;
    void viewWillLayoutSubviews() override;
    void display();
    void windows();
    void network();
    void bluetooth();
    void sound();
    void trackpad();
    void keyboard();
    void lumen();
    void battery();
    void agent();
    void about();

    // Everything below moves y_ down the page.
    struct Row {
        double top, center;
    };
    void intro(const std::string &text);
    double group(const std::string &title); // the center of its line, for what stands at its right end
    Row row(const std::string &name, const std::string &caption = {}, double trailing = 0, const Picture &image = {},
            const Type &type = type::control);
    void switchRow(const std::string &name, const std::string &caption, std::optional<bool> on,
                   std::function<void(bool)> change, bool enabled = true);
    void segmentRow(const std::string &name, const std::string &caption, double width, const std::vector<Choice> &choices,
                    const std::string &value, std::function<void(const std::string &)> change, bool enabled = true);
    void sliderLine(double fraction, const std::string &name, const char *low, const char *high,
                    std::function<void(double)> change, bool enabled = true, bool continuous = true);
    void facts(const std::vector<std::pair<std::string, std::string>> &values);
    void note(const std::string &message, bool warning = false);
    void barPlan(const std::string &edge);

    // Asks a second time in the same place, for four seconds
    void confirm(std::string key, Action apply);

    double right() const { return left_ + width_; }

    Model &model_;
    Section section_;
    Host host_;
    std::string pending_;
    size_t confirmation_ = 0;
    Form form_;
    std::shared_ptr<uiui::ScrollView> scroll_;
    double left_ = 0, width_ = 0, y_ = 0;
};
} // namespace settings
