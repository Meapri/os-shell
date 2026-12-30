// The two sheets over the window: the infrared camera's, and the wheel for an exact brightness.
#pragma once
#include "Controls.h"
#include "Model.h"
#include "UiUi/Controllers/ViewController.h"

namespace settings {
class Sheet : public uiui::ViewController {
    public:
    // Form sheet of this size, or as much of its height as the window has. Not from a constructor: the presentation
    // needs a sheet that is already owned.
    void configure(ipr::Size size);
    void printTargets(const Node &window) const { form_.targets.print(window); }
    void moveFocus(int step) { form_.moveFocus(step); }
    bool useFocus(Form::Key key) { return form_.useFocus(key); }

    protected:
    void viewDidLoad() override;
    // The ground and the line with the title and the way out. Returns what to set the rest on.
    Node header(const std::string &title, const std::string &closeName, Action close, bool dark);
    Form form_;

    private:
    Node ground_;
};

class LumenIdStudio final : public Sheet {
    public:
    static constexpr ipr::Size kSize{520, 508};
    LumenIdStudio(Model &model, Action retry, Action close);
    void refresh();
    // Lets go of the last picture
    void stop();

    private:
    void viewWillLayoutSubviews() override;
    void updateCamera();
    Model &model_;
    Action retry_, close_;
    std::shared_ptr<uiui::ImageView> photo_;
    std::shared_ptr<uiui::ImageView> frame_; // around the face, while there is one
    LumenIdScan::Phase phase_ = LumenIdScan::Phase::Closed;
    int step_ = -1, total_ = 0;
    bool good_ = false, detected_ = false, pictured_ = false;
    std::string message_, detail_;
};

class BrightnessSheet final : public Sheet {
    public:
    static constexpr ipr::Size kSize{368, 56 + 216 + 24 + 44 + 24};
    BrightnessSheet(Model &model, Action close);
    ~BrightnessSheet() override;

    private:
    class Percent;
    void viewWillLayoutSubviews() override;
    Model &model_;
    Action close_;
    std::shared_ptr<Percent> percent_;
};
} // namespace settings
