// The sheets over the window: the infrared camera's, the wheel for an exact brightness, and a question before a deletion.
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
    // The ground, alone or with the line of the title and the way out. Returns what to set the rest on.
    Node ground(bool dark);
    Node header(const std::string &title, const std::string &closeName, Action close, bool dark);
    Form form_;

    private:
    Node ground_;
};

class LumenIdStudio final : public Sheet {
    public:
    static constexpr ipr::Size kSize{460, 444};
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
    static constexpr ipr::Size kSize{320, 48 + 180 + 20 + 34 + 20};
    BrightnessSheet(Model &model, Action close);
    ~BrightnessSheet() override;

    private:
    class Percent;
    void viewWillLayoutSubviews() override;
    Model &model_;
    Action close_;
    std::shared_ptr<Percent> percent_;
};

// The SDK's alert has buttons for a thumb; this has the other sheets' measures.
class QuestionSheet final : public Sheet {
    public:
    QuestionSheet(Model &model, std::string question, std::string verb, Action apply, Action close);
    ipr::Size size() const;

    private:
    void viewWillLayoutSubviews() override;
    Model &model_;
    std::string question_, verb_;
    Action apply_, close_;
};
} // namespace settings
