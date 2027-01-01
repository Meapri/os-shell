#include "Sheets.h"
#include "Scene/ImageContent.h"
#include "UiUi/Controllers/Presentation/SheetPresentationController.h"
#include "UiUi/Views/PickerView/PickerView.h"
#include <algorithm>
#include <cmath>

namespace settings {
namespace {
using Phase = LumenIdScan::Phase;
using Kind = LumenIdScan::Kind;
constexpr double kRadius = 24, kEdge = 20, kHeader = 48;

// One copy of the camera's grey, mirrored once, since the camera does not. Never cached, never on a disk.
class InfraredFrame final : public ipr::ImageSource {
    public:
    explicit InfraredFrame(const LumenIdScan &scan) : side_(size_t(scan.previewSide)), data_(scan.preview) {}
    ipr::Size pixelSize() const override { return {double(side_), double(side_)}; }
    bool isOpaque() const override { return true; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        if (!side_ || data_.size() != side_ * side_ || !width || !height) return false;
        pixels.resize(width * height * 4);
        std::vector<size_t> xMap(width);
        for (size_t x = 0; x < width; ++x) xMap[x] = side_ - 1 - (x * side_ / width);
        auto *dst = reinterpret_cast<uint32_t *>(pixels.data());
        for (size_t y = 0; y < height; ++y) {
            const uint8_t *srcRow = data_.data() + (y * side_ / height) * side_;
            uint32_t *dstRow = dst + y * width;
            for (size_t x = 0; x < width; ++x) {
                const uint32_t v = srcRow[xMap[x]];
                dstRow[x] = 0xFF000000u | (v << 16) | (v << 8) | v;
            }
        }
        return true;
    }

    private:
    size_t side_;
    std::vector<uint8_t> data_;
};
} // namespace

// ---- Sheet ----

void Sheet::configure(ipr::Size size) {
    setModalPresentationStyle(uiui::PresentationStyle::FormSheet);
    setModalInPresentation(true);
    setPreferredContentSize(size);
    if (auto sheet = sheetPresentationController()) {
        using Detent = uiui::SheetPresentationController::Detent;
        sheet->setPrefersPageSizing(false);
        sheet->setPreferredCornerRadius(kRadius);
        sheet->setPrefersGrabberVisible(false);
        sheet->setDetents({Detent::custom("content", [height = size.height](const auto &context) {
            return std::optional(std::min(height, context.maximumDetentValue));
        })});
    }
}

void Sheet::viewDidLoad() {
    ground_ = std::make_shared<View>();
    view()->addSubview(ground_);
}

Node Sheet::ground(bool dark) {
    const auto bounds = view()->bounds();
    form_.begin(Theme(dark));
    // Opaque like the window: its canvas in Standard, the lighter grey of a card in the dark
    view()->setTintColor(form_.colors.ink);
    ground_->setFrame(bounds);
    ground_->setBackgroundColor(dark ? form_.colors.card : form_.colors.canvas);
    round(ground_, kRadius);
    // The SDK's glass behind a sheet would still show its bright rim around the opaque ground
    for (auto up = view()->superview(); up; up = up->superview())
        for (const auto &part : up->subviews())
            if (part->layer()->name() == "SheetGlassGroup") part->setAlpha(0);
    return ground_;
}

Node Sheet::header(const std::string &title, const std::string &closeName, Action close, bool dark) {
    ground(dark);
    const auto bounds = view()->bounds();
    form_.text(ground_, {kEdge, 13}, bounds.size.width - 2 * kEdge - 40, title, type::sheet, form_.colors.ink);
    form_.grey(ground_, {bounds.size.width - 10 - 28, 10, 28, 28}, closeName, "", std::move(close), symbol("xmark", 11.5));
    return ground_;
}

// ---- Lumen ID ----

LumenIdStudio::LumenIdStudio(Model &model, Action retry, Action close)
    : model_(model), retry_(std::move(retry)), close_(std::move(close)) {}

void LumenIdStudio::refresh() {
    const auto &scan = model_.scan;
    const bool pictured = scan.running() && !scan.preview.empty();
    // A frame changes the picture. Only news changes the words.
    if (scan.phase != phase_ || scan.step != step_ || scan.message != message_ || scan.detail != detail_ ||
        scan.good != good_ || bool(scan.face) != detected_ || scan.total != total_ || pictured != pictured_) {
        phase_ = scan.phase;
        step_ = scan.step;
        total_ = scan.total;
        message_ = scan.message;
        detail_ = scan.detail;
        good_ = scan.good;
        detected_ = bool(scan.face);
        pictured_ = pictured;
        view()->setNeedsLayout();
    }
    updateCamera();
}

void LumenIdStudio::stop() {
    form_.stopIndicators();
    if (photo_) photo_->setImage(nullptr);
}

void LumenIdStudio::updateCamera() {
    if (!photo_) return;
    const auto &scan = model_.scan;
    const bool pictured = scan.running() && !scan.preview.empty();
    photo_->setImage(pictured ? uiui::Image::fromSource(std::make_shared<InfraredFrame>(scan)) : nullptr);
    if (!frame_) return;
    frame_->setHidden(!pictured || !scan.face);
    if (const auto face = scan.face) {
        const double side = photo_->bounds().size.width;
        const double w = std::clamp(face->size * 1.3, .24, .96) * side;
        frame_->setFrame({std::clamp((1 - face->cx) * side - w / 2, 0., side - w),
                          std::clamp(face->cy * side - w / 2, 0., side - w), w, w});
        // Bright once the face is where it should be. The words say the same
        frame_->setTintColor(Color::withWhite(1, scan.good ? 1.f : .5f));
    }
}

void LumenIdStudio::viewWillLayoutSubviews() {
    const double w = view()->bounds().size.width, h = view()->bounds().size.height;
    const auto &scan = model_.scan;
    if (w < 320 || h < 280 || !scan.open()) return;
    const bool enroll = scan.kind == Kind::Enroll, live = scan.running();
    const bool done = scan.phase == Phase::Done, failed = scan.phase == Phase::Failed;
    const Node body = header(enroll ? "얼굴 등록" : "인식 테스트", "lumen/닫기", close_, model_.dark());
    const auto &t = form_.colors;

    // Title 48, words and actions 96, the gap between 20: what is left is the picture's, in its own proportions
    const double side = std::floor(std::min({w - 2 * kEdge, 448., 280., h - 164}));
    const auto stage = form_.place(body, {(w - side) / 2, kHeader, side, side});
    stage->setUserInteractionEnabled(false);
    round(stage, 14);
    stage->setClipsToBounds(true);
    stage->setBackgroundColor(t.fill);
    const bool pictured = live && !scan.preview.empty();
    if (live) form_.busy(stage, {side / 2, side / 2}, !pictured, true);
    else form_.icon(stage, {side / 2 - 28, side / 2 - 28}, symbol(done ? "checkmark.circle" : "exclamationmark.circle", 48),
                    t.ink, 56);
    photo_ = form_.place<uiui::ImageView>(stage, {0, 0, side, side});
    photo_->setContentGravity(ipr::ContentGravity::Resize);
    frame_ = form_.place<uiui::ImageView>(photo_, frame_ ? frameOf(*frame_) : ipr::Rect{});
    frame_->setContentGravity(ipr::ContentGravity::Resize);
    frame_->setImage(brackets());

    const double top = kHeader + side + kEdge, action = 84;
    const double column = w - 2 * kEdge - action - 18;
    std::string message = scan.message.empty() ? "카메라를 준비하고 있어요" : scan.message, detail = scan.detail;
    if (detail.empty() && live)
        detail = scan.phase == Phase::Authorizing ? "암호를 입력하면 카메라를 켜요" :
                 !pictured ? "적외선 카메라를 켜고 있어요" :
                 !scan.face ? "얼굴이 보이지 않아요. 화면 가운데에 맞춰 주세요" :
                 scan.good ? "그대로 잠시만 있어 주세요" : "카메라와의 거리를 조금 바꿔 주세요";
    double y = top + form_.paragraph(body, {kEdge, top}, column, message, type::name, t.ink) + 2;
    y += form_.paragraph(body, {kEdge, y}, column, detail, type::label, t.sub);
    if (enroll && (live || done) && scan.total > 0 && y + type::meta.line <= h - kEdge) {
        const int step = std::clamp(scan.step, 0, scan.total);
        const auto count = std::to_string(step) + " / " + std::to_string(scan.total);
        const double line = h - kEdge - type::meta.line;
        form_.progress(body, {kEdge, line + 6, column - 52, 4}, double(step) / scan.total);
        form_.text(body, {kEdge + column - 40, line}, 40, count, type::meta, t.sub, TextAlignment::Right);
    }
    const ipr::Rect button{w - kEdge - action, h - kEdge - 34, action, 34};
    if (failed) form_.filled(body, button, "lumen/다시 시도", "다시 시도", retry_);
    else if (done) form_.filled(body, button, "lumen/완료", "완료", close_);
    else form_.grey(body, button, "lumen/취소", "취소", close_);
    form_.finish();
    updateCamera();
}

// ---- Brightness ----

class BrightnessSheet::Percent final : public uiui::PickerViewDataSource, public uiui::PickerViewDelegate {
    public:
    int numberOfComponents(uiui::PickerView &) override { return 1; }
    int numberOfRowsInComponent(uiui::PickerView &, int) override { return 101; }
    std::string titleForRow(uiui::PickerView &, int row, int) override { return std::to_string(row) + "%"; }
    void didSelectRow(uiui::PickerView &, int row, int) override { chosen = row; }
    int chosen = 0;
    bool placed = false;
};

BrightnessSheet::BrightnessSheet(Model &model, Action close)
    : model_(model), close_(std::move(close)), percent_(std::make_shared<Percent>()) {
    percent_->chosen = std::clamp(int(std::lround(model.brightness().value * 100)), 0, 100);
}

BrightnessSheet::~BrightnessSheet() = default;

void BrightnessSheet::viewWillLayoutSubviews() {
    const double w = view()->bounds().size.width, h = view()->bounds().size.height;
    if (w < 300 || h < 260) return;
    const Node body = header("화면 밝기", "밝기/닫기", close_, model_.dark());
    auto wheel = form_.place<uiui::PickerView>(body, {(w - 280) / 2, kHeader, 280, 180});
    if (!percent_->placed) {
        percent_->placed = true;
        wheel->setDataSource(percent_);
        wheel->setDelegate(percent_);
        wheel->selectRow(percent_->chosen, 0);
    }
    // The wheel may pass a hundred values on its way. The screen takes the one it is left at.
    form_.filled(body, {kEdge, h - kEdge - 34, w - 2 * kEdge, 34}, "밝기/적용", "적용", [this] {
        model_.setBrightness(percent_->chosen / 100.);
        close_();
    });
    form_.finish();
}

// ---- Question ----

namespace {
constexpr double kQuestionWidth = 320, kAnswer = 34, kBetween = 8;
constexpr double kWords = kQuestionWidth - 2 * kEdge;
} // namespace

QuestionSheet::QuestionSheet(Model &model, std::string question, std::string verb, Action apply, Action close)
    : model_(model), question_(std::move(question)), verb_(std::move(verb)), apply_(std::move(apply)),
      close_(std::move(close)) {}

ipr::Size QuestionSheet::size() const {
    return {kQuestionWidth, kEdge + Form::heightOf(kWords, question_, type::control) + 18 + kAnswer + kEdge};
}

void QuestionSheet::viewWillLayoutSubviews() {
    const double w = view()->bounds().size.width, h = view()->bounds().size.height;
    if (w < kQuestionWidth || h < kEdge + kAnswer + kEdge) return;
    const Node body = ground(model_.dark());
    form_.paragraph(body, {kEdge, kEdge}, kWords, question_, type::control, form_.colors.ink);
    const double wide = (w - 2 * kEdge - kBetween) / 2, top = h - kEdge - kAnswer;
    form_.grey(body, {kEdge, top, wide, kAnswer}, "물음/취소", "취소", close_);
    form_.grey(body, {w - kEdge - wide, top, wide, kAnswer}, "물음/" + verb_, verb_, [this] {
        const auto apply = apply_; // closing may let go of this sheet
        close_();
        apply();
    });
    form_.finish();
}
} // namespace settings
