#include "Pages.h"
#include "UiUi/Controllers/SplitViewController/SplitViewController.h"
#include "UiUi/Views/ScrollView/ScrollEdgeEffect.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace settings {
namespace {
constexpr double kGroupGap = 28, kIconText = 32;

std::string percentage(double fraction) { return std::to_string(std::lround(fraction * 100)) + "%"; }

std::string number(double value, int places = 1) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(places) << value;
    return out.str();
}

std::string duration(int minutes) {
    if (minutes < 60) return std::to_string(minutes) + "분";
    return std::to_string(minutes / 60) + "시간" + (minutes % 60 ? " " + std::to_string(minutes % 60) + "분" : "");
}

std::string glassesLabel(const std::vector<LumenIdProfile> &profiles) {
    std::string label = "안경 쓴 모습";
    for (int n = 2; std::ranges::any_of(profiles, [&](const auto &p) { return p.label == label; }); ++n)
        label = "안경 쓴 모습 " + std::to_string(n);
    return label;
}
} // namespace

Page::Page(Model &model, Section section, Host host) : model_(model), section_(section), host_(std::move(host)) {}

void Page::viewDidLoad() {
    scroll_ = std::make_shared<uiui::ScrollView>();
    scroll_->setContentInsetAdjustmentBehavior(uiui::ScrollViewContentInsetAdjustmentBehavior::Always);
    scroll_->setShowsHorizontalScrollIndicator(false);
    scroll_->setDelaysContentTouches(false);
    scroll_->setBounces(false);
    scroll_->topEdgeEffect().setStyle(uiui::ScrollEdgeEffectStyle::Soft);
    setContentScrollView(scroll_, uiui::ScreenEdge::Top);
    view()->addSubview(scroll_);
}

void Page::refresh() {
    if (isViewLoaded()) view()->setNeedsLayout();
}

void Page::scrollBy(double points) {
    if (!scroll_) return;
    const double y = std::clamp(scroll_->contentOffset().y + points, scroll_->minimumContentOffset().y,
                                std::max(scroll_->minimumContentOffset().y, scroll_->maximumContentOffset().y));
    scroll_->setContentOffset({0, y}, true);
}

void Page::moveFocus(int step) {
    if (const auto ring = form_.moveFocus(step)) scroll_->scrollRectToVisible(*ring);
}

void Page::confirm(std::string key, Action apply) {
    const auto version = ++confirmation_;
    if (pending_ == key) {
        pending_.clear();
        apply();
    } else {
        pending_ = std::move(key);
        auto weak = std::weak_ptr(std::static_pointer_cast<Page>(shared_from_this()));
        model_.after(4000, [weak, version] {
            if (auto page = weak.lock(); page && page->confirmation_ == version) {
                page->pending_.clear();
                page->refresh();
            }
        });
    }
    refresh();
}

void Page::viewWillLayoutSubviews() {
    // The page lies under the navigation, too. Its safe area says where the reading column starts.
    const auto size = view()->bounds().size;
    const auto split = splitViewController();
    const double start = split ? split->primaryColumnWidth() : 0, column = size.width - start;
    if (column < 300 || size.height < 240) return;
    scroll_->setFrame({start, 0, column, size.height});
    const double margin = marginFor(column);
    width_ = std::min(560., column - 2 * margin);
    left_ = margin;
    y_ = 0;
    form_.begin(Theme(model_.dark()));
    switch (section_) {
        case Section::Display: display(); break;
        case Section::Network: network(); break;
        case Section::Bluetooth: bluetooth(); break;
        case Section::Sound: sound(); break;
        case Section::Keyboard: keyboard(); break;
        case Section::Windows: windows(); break;
        case Section::Agent: agent(); break;
        case Section::Battery: battery(); break;
        case Section::Trackpad: trackpad(); break;
        case Section::LumenId: lumen(); break;
        case Section::About: about(); break;
    }
    note(model_.failure, true);
    form_.finish();
    scroll_->setContentSize({column - view()->safeAreaInsets().right, y_ + 32});
}

// ---- Setting type ----

void Page::intro(const std::string &text) {
    if (!text.empty()) y_ += form_.paragraph(scroll_, {left_, y_}, width_, text, type::label, form_.colors.sub);
}

double Page::group(const std::string &title) {
    if (y_ > 0) y_ += kGroupGap;
    form_.text(scroll_, {left_, y_}, width_ - 140, title, type::group, form_.colors.ink);
    const double center = y_ + type::group.line / 2;
    y_ += type::group.line + 4;
    return center;
}

Page::Row Page::row(const std::string &name, const std::string &caption, double trailing, const Picture &image,
                    const Type &type) {
    const auto &t = form_.colors;
    const double x = left_ + (image ? kIconText : 0), w = right() - x - (trailing > 0 ? trailing + 20 : 0);
    const double top = y_;
    double height = 52, name_y = top + (52 - type.line) / 2;
    if (!caption.empty()) {
        name_y = top + 12;
        const double lines = form_.paragraph(scroll_, {x, name_y + type.line + 2}, w, caption, type::label, t.sub);
        height = 12 + type.line + 2 + lines + 12;
    }
    form_.text(scroll_, {x, name_y}, w, name, type, t.ink);
    if (image) form_.icon(scroll_, {left_, name_y + type.line / 2 - 10}, image, t.ink);
    y_ += height;
    return {top, top + height / 2};
}

void Page::switchRow(const std::string &name, const std::string &caption, std::optional<bool> on,
                     std::function<void(bool)> change, bool enabled) {
    // What is not known is not "off"
    const auto r = row(name, on ? caption : "지금 값을 아직 확인하지 못했어요", 63);
    form_.toggle(scroll_, right(), r.center, name, on.value_or(false), std::move(change), enabled && on.has_value());
}

void Page::segmentRow(const std::string &name, const std::string &caption, double width,
                      const std::vector<Choice> &choices, const std::string &value,
                      std::function<void(const std::string &)> change, bool enabled) {
    const auto r = row(name, caption, width);
    form_.segments(scroll_, {right() - width, r.center - 16, width, 32}, name, choices, value, std::move(change), enabled);
}

void Page::sliderLine(double fraction, const std::string &name, const char *low, const char *high,
                      std::function<void(double)> change, bool enabled, bool continuous) {
    const auto &t = form_.colors;
    const double inset = low ? kIconText : 0;
    if (low) {
        form_.icon(scroll_, {left_, y_ + 14}, symbol(low), t.sub);
        form_.icon(scroll_, {right() - 20, y_ + 14}, symbol(high), t.sub);
    }
    form_.slider(scroll_, {left_ + inset, y_, width_ - 2 * inset, 48}, name, fraction, std::move(change), enabled,
                 continuous);
    y_ += 48;
}

void Page::facts(const std::vector<std::pair<std::string, std::string>> &values) {
    double names = 0;
    for (const auto &[name, _] : values) names = std::max(names, textWidth(name, type::label));
    const double x = left_ + std::max(96., names) + 20;
    y_ += 4;
    for (const auto &[name, value] : values) {
        form_.text(scroll_, {left_, y_ + 6}, names + 2, name, type::label, form_.colors.sub);
        y_ += 12 + form_.paragraph(scroll_, {x, y_ + 6}, right() - x, value.empty() ? "알 수 없어요" : value, type::label,
                                   form_.colors.ink);
    }
}

void Page::note(const std::string &message, bool warning) {
    if (message.empty()) return;
    y_ += 8;
    y_ += form_.paragraph(scroll_, {left_, y_}, width_, message, type::label,
                          warning ? form_.colors.danger : form_.colors.sub) + 4;
}

// ---- Screen ----

// The screen in small, with one line where the bar is.
void Page::barPlan(const std::string &edge) {
    const auto &t = form_.colors;
    const double w = 96, h = 64;
    auto screen = form_.place(scroll_, {left_, y_ + 6, w, h});
    screen->setUserInteractionEnabled(false);
    screen->setBackgroundColor(t.hover());
    round(screen, 8);
    const bool vertical = edge == "left" || edge == "right";
    const double length = vertical ? 36 : 56, inset = 6, thick = 4;
    ipr::Rect bar = vertical ? ipr::Rect{edge == "left" ? inset : w - inset - thick, (h - length) / 2, thick, length}
                             : ipr::Rect{(w - length) / 2, edge == "top" ? inset : h - inset - thick, length, thick};
    auto line = form_.place(screen, bar);
    line->setBackgroundColor(t.point);
    round(line, thick / 2);
}

void Page::display() {
    const auto &t = form_.colors;
    const auto brightness = model_.brightness();
    intro(model_.displaySummary());

    group("밝기");
    const auto r = row("화면 밝기", brightness.available ? "" : "밝기를 조절할 수 없는 화면이에요", 170);
    const double percent = std::round(brightness.value * 100);
    if (brightness.available) {
        form_.stepper(scroll_, right(), r.center, "화면 밝기 미세 조정", percent,
                      [this](double value) { model_.setBrightness(value / 100); });
        // The exact number opens the wheel
        form_.link(scroll_, right() - 94 - 16, r.center, "화면 밝기 값", percentage(brightness.value), host_.pickBrightness);
    }
    sliderLine(brightness.value, "화면 밝기", "sun.min", "sun.max.fill",
               [this](double value) { model_.setBrightness(value); }, brightness.available);

    group("모양");
    segmentRow("테마", t.dark ? "지금은 어둡게 보고 있어요" : "지금은 밝게 보고 있어요", 144,
               {{"라이트", "light", "sun.max.fill"}, {"다크", "dark", "moon.fill"}}, t.dark ? "dark" : "light",
               [this](auto &choice) { model_.setDark(choice == "dark"); });

    group("작업 표시줄");
    const auto &prefs = model_.barPrefs();
    barPlan(prefs.edge);
    const double x = left_ + 96 + 20;
    const auto place = prefs.edge == "top" ? "화면 위쪽에 있어요" : prefs.edge == "left" ? "화면 왼쪽에 있어요" :
                       prefs.edge == "right" ? "화면 오른쪽에 있어요" : "화면 아래쪽에 있어요";
    form_.text(scroll_, {x, y_ + 6}, right() - x, place, type::control, t.ink);
    form_.segments(scroll_, {x, y_ + 38, right() - x, 32}, "위치",
                   {{"상단", "top"}, {"하단", "bottom"}, {"좌측", "left"}, {"우측", "right"}}, prefs.edge,
                   [this](auto &edge) { model_.setBarEdge(edge); });
    y_ += 78;
    switchRow("자동 숨김", "창이 열려 있을 때 작업 표시줄을 숨겨요", prefs.autoHide,
              [this](bool hidden) { model_.setBarAutoHide(hidden); });

    if (!model_.fontName.empty()) {
        group("글꼴");
        facts({{"시스템 글꼴", model_.fontName}});
    }
}

void Page::windows() {
    const auto &layout = model_.hyprland.layout();
    intro("창이 놓이는 방식과 끌어서 옮기는 방법을 정해요");
    group("기본 레이아웃");
    y_ += 8;
    form_.segments(scroll_, {left_, y_, width_, 32}, "기본 레이아웃",
                   {{"가로 스크롤", "scrolling"}, {"타일 분할", "dwindle"}, {"한 창씩", "monocle"}}, layout,
                   [this](auto &next) { model_.setLayout(next); });
    y_ += 32 + 12;
    intro(layout == "scrolling" ? "창을 가로로 나열하고 좌우로 이동해요" :
          layout == "dwindle" ? "새 창이 열릴 때마다 화면을 나눠요" :
          layout == "monocle" ? "한 번에 하나의 창을 넓게 표시해요" : "지금 레이아웃을 확인하고 있어요");

    group("창 버튼");
    segmentRow("창 버튼 위치", "최소화, 최대화, 닫기", 200, {{"왼쪽 위", "left"}, {"오른쪽 위", "right"}},
               model_.barPrefs().windowControlsCorner, [this](auto &side) { model_.setWindowControlsCorner(side); });

    group("이동과 크기 조절");
    switchRow("창 스냅", "창을 화면 가장자리로 끌면 크기를 맞춰요", model_.snap, [this](bool on) { model_.setSnap(on); });
    switchRow("테두리 드래그 리사이즈", "창 테두리를 끌어 크기를 바꿔요", model_.resizeOnBorder,
              [this](bool on) { model_.setResizeOnBorder(on); });
    note(model_.windowsStatus);
}

// ---- Connections ----

void Page::network() {
    const auto &t = form_.colors;
    const auto &net = model_.system.network();
    const bool on = net.available && net.wifiEnabled;
    switchRow("Wi-Fi", !net.available ? "이 컴퓨터에서 무선 장치를 찾지 못했어요" : on ? "켜져 있어요" : "꺼져 있어요", on,
              [this](bool value) { model_.system.setWifiEnabled(value); }, net.available);
    if (!on) {
        if (net.available) note("Wi-Fi를 켜면 주변 네트워크를 찾아요");
        return;
    }
    Model::Wifi current{net.ssid, net.signal};
    for (const auto &item : model_.networks) if (item.connected) current = item;
    group("현재 연결");
    if (current.ssid.empty()) row("연결된 네트워크가 없어요");
    else row(current.ssid, "연결됨 · 신호 " + std::to_string(current.signal) + "%", 0, symbol("wifi"), type::name);

    const bool looking = model_.scanning || model_.rescanning;
    const double center = group("주변 네트워크");
    form_.busy(scroll_, {right() - 82, center}, looking);
    form_.link(scroll_, right(), center, "주변 네트워크", looking ? "찾는 중" : "새로고침",
               looking ? Action{} : Action([this] { model_.scanWifi(true); }));
    note(model_.wifiStatus);
    size_t others = 0;
    for (const auto &item : model_.networks) {
        if (item.connected) continue;
        ++others;
        const bool busy = model_.wifiTarget == item.ssid;
        const std::string kind = item.saved ? "저장됨" : item.secured ? "암호 필요" : "공개";
        const auto r = row(item.ssid, kind + " · 신호 " + std::to_string(item.signal) + "%", 60,
                           symbol(item.secured && !item.saved ? "lock" : "wifi"));
        form_.link(scroll_, right(), r.center, item.ssid, busy ? "연결 중" : "연결",
                   model_.wifiTarget.empty() ? Action([this, item] { model_.connectWifi(item); }) : Action{}, t.point);
    }
    if (!others)
        row(looking || !model_.networksKnown ? "주변 네트워크를 찾고 있어요" : "다른 네트워크가 없어요");
}

void Page::bluetooth() {
    const auto &radio = model_.system.bluetooth();
    const bool on = radio.available && radio.powered;
    switchRow("블루투스", !radio.available ? "이 컴퓨터에서 블루투스 장치를 찾지 못했어요" : on ? "켜져 있어요" : "꺼져 있어요", on,
              [this](bool value) { model_.system.setBluetoothEnabled(value); }, radio.available);
    if (!on) {
        if (radio.available) note("블루투스를 켜면 페어링한 기기에 연결할 수 있어요");
        return;
    }
    note(model_.bluetoothStatus);
    const auto list = [&](bool connected) {
        for (const auto &device : radio.devices) {
            if (device.connected != connected) continue;
            const auto has = [&](const char *kind) { return device.icon.find(kind) != std::string::npos; };
            const auto glyph = has("mouse") ? "computermouse" : has("audio") ? "headphones" :
                               has("keyboard") ? "keyboard" : "bluetooth";
            const auto name = device.name.empty() ? device.address : device.name;
            std::string state = connected ? "연결됨" : "연결 안 됨";
            if (device.battery >= 0) state += " · 배터리 " + std::to_string(device.battery) + "%";
            const auto r = row(name, state, 72, symbol(glyph), connected ? type::name : type::control);
            // Only this row waits, not the list
            const bool busy = model_.bluetoothBusy.contains(device.address);
            form_.link(scroll_, right(), r.center, name, busy ? "기다리는 중" : connected ? "연결 해제" : "연결",
                       busy ? Action{} : Action([this, device] { model_.toggleBluetoothDevice(device); }));
        }
    };
    const auto connected = std::ranges::count_if(radio.devices, [](const auto &d) { return d.connected; });
    group("연결된 기기");
    if (connected) list(true);
    else row("연결된 기기가 없어요");
    if (size_t(connected) < radio.devices.size()) {
        group("페어링한 기기");
        list(false);
    }
}

void Page::sound() {
    const auto &t = form_.colors;
    const auto &audio = model_.system.audio();
    const auto level = [&](const std::string &name, const std::string &caption, bool available, double value) {
        const auto r = row(name, available ? caption : "연결된 장치를 찾지 못했어요", 60);
        if (available)
            form_.text(scroll_, {right() - 60, r.center - 11}, 60, percentage(value), type::chosen, t.ink,
                       TextAlignment::Right);
    };
    group("출력");
    level("출력 음량", audio.muted ? "음소거되어 있어요" : "기본 출력 장치", audio.available, audio.volume);
    sliderLine(audio.volume, "출력 음량", "speaker.fill", "speaker.wave.3.fill",
               [this](double value) { model_.system.setVolume(value); }, audio.available);
    switchRow("음소거", "출력 장치의 소리를 꺼요", audio.muted, [this](bool) { model_.system.toggleMute(); },
              audio.available);
    group("마이크");
    level("입력 음량", audio.microphoneMuted ? "음소거되어 있어요" : "기본 입력 장치", audio.microphoneAvailable,
          audio.microphoneVolume);
    switchRow("마이크 음소거", "모든 앱에서 소리 입력을 막아요", audio.microphoneMuted,
              [this](bool) { model_.system.toggleMicrophoneMute(); }, audio.microphoneAvailable);
}

// ---- Input ----

void Page::trackpad() {
    const auto &t = form_.colors;
    const auto config = model_.inputs.value_or(InputsConfig{});
    const auto speed = [&](const char *name, InputKey key, std::optional<double> value, double low, double high) {
        const auto r = row(name, "", 80);
        form_.text(scroll_, {right() - 80, r.center - 11}, 80, value ? number(*value, 2) + "배" : "값 없음", type::chosen,
                   t.ink, TextAlignment::Right);
        sliderLine((value.value_or(1.) - low) / (high - low), name, nullptr, nullptr,
                   [this, key, low, high](double at) {
                       model_.setInput(key, number(std::round((low + at * (high - low)) * 20) / 20, 2));
                   }, value.has_value(), false);
        form_.text(scroll_, {left_, y_ - 4}, 80, "느리게", type::meta, t.sub);
        form_.text(scroll_, {right() - 80, y_ - 4}, 80, "빠르게", type::meta, t.sub, TextAlignment::Right);
        y_ += 22;
    };
    group("속도");
    speed("포인터 속도", InputKey::PointerSpeed, config.pointerSpeed, .6, 1.6);
    speed("스크롤 속도", InputKey::ScrollSpeed, config.scrollSpeed, .5, 2.);
    group("드래그");
    switchRow("3손가락 드래그", "세 손가락으로 쓸어 창이나 항목을 옮겨요", config.drag3fg,
              [this](bool on) { model_.setInput(InputKey::Drag3fg, on ? "1" : "0"); });
    switchRow("탭 앤 드래그", "두 번 탭한 뒤 손가락을 떼지 않고 움직여요", config.tapAndDrag,
              [this](bool on) { model_.setInput(InputKey::TapAndDrag, on ? "true" : "false"); });
    note(model_.inputs ? model_.inputsStatus : "트랙패드 설정 파일을 찾지 못했어요");
}

void Page::keyboard() {
    const auto &ime = model_.system.ime();
    const auto config = model_.inputs.value_or(InputsConfig{});
    group("한울 입력기");
    auto r = row(!ime.running ? "실행되지 않았어요" : ime.mode == "hangul" ? "한글 입력 중" : "영문 입력 중", "", 72, {},
                 type::name);
    form_.link(scroll_, right(), r.center, "한/영 전환", "한/영 전환",
               ime.running ? Action([this] { model_.system.toggleIme(); }) : Action{});
    switchRow("자동 시작", "로그인하면 한울 입력기를 실행해요",
              model_.imeKnown ? std::optional(model_.imeEnabled) : std::nullopt,
              [this](bool enabled) { model_.setImeEnabled(enabled); });
    r = row("입력기 서비스", !model_.imeStatus.empty() ? model_.imeStatus : !model_.imeKnown ? "상태를 확인하고 있어요" :
            model_.imeActive ? "실행 중이에요" : "멈춰 있어요", 72);
    form_.link(scroll_, right(), r.center, "다시 시작", model_.imeRestarting ? "시작 중" : "다시 시작",
               model_.imeRestarting ? Action{} : Action([this] { model_.restartIme(); }));

    group("키 반복");
    const auto repeat = [&](const std::string &name, InputKey key, std::optional<int> now, const char *unit,
                            const char *before, std::array<int, 3> values) {
        const auto label = [&](int value) { return before + std::to_string(value) + unit; };
        std::vector<Choice> choices;
        for (int value : values) choices.push_back({label(value), std::to_string(value)});
        segmentRow(name, now ? "지금 " + label(*now) : "설정 파일에 값이 없어요", 252, choices,
                   now ? std::to_string(*now) : "", [this, key](auto &value) { model_.setInput(key, value); },
                   now.has_value());
    };
    repeat("반복 시작까지", InputKey::RepeatDelay, config.repeatDelay, "ms", "", {250, 350, 500});
    repeat("반복 속도", InputKey::RepeatRate, config.repeatRate, "회", "초당 ", {20, 31, 40});
    note(model_.inputs ? model_.inputsStatus : "키보드 설정 파일을 찾지 못했어요");
}

// ---- This machine ----

void Page::lumen() {
    const auto &t = form_.colors;
    const auto &id = model_.lumenId;
    const bool busy = model_.lumenIdBusy, ready = id.ready() && !busy, faces = !id.profiles.empty();
    // The first cause that holds, not the last symptom
    const std::string status = !id.known ? "얼굴 인식 장치를 확인하고 있어요" :
                               !id.daemonOnline ? "Lumen ID 서비스에 연결하지 못했어요" :
                               !id.cameraAvailable ? "적외선 카메라를 찾지 못했어요" :
                               !id.modelsReady ? "얼굴 인식 모델이 아직 준비되지 않았어요" :
                               !faces ? "먼저 아래에서 얼굴을 등록해 주세요" :
                               id.enabled ? "잠금 화면에서 얼굴을 확인해요" : "지금은 암호로만 잠금을 풀어요";
    const bool settable = id.daemonOnline && !busy;
    auto r = row("얼굴로 잠금 해제", status, 63);
    form_.toggle(scroll_, right(), r.center, "Lumen ID 사용", id.enabled,
                 [this](bool on) { model_.setLumenIdEnabled(on); }, settable);
    r = row("인식 후 바로 열기", id.autoDismiss ? "얼굴을 인식하면 바로 잠금이 풀려요" : "인식한 뒤 키를 누르면 잠금이 풀려요", 63);
    form_.toggle(scroll_, right(), r.center, "즉시 잠금 해제", id.autoDismiss,
                 [this](bool on) { model_.setLumenIdAutoDismiss(on); }, settable);
    note(model_.lumenIdStatus);
    if (id.known && !id.ready()) {
        r = row("장치 상태", "연결을 고친 뒤 다시 확인해 주세요", 72);
        form_.link(scroll_, right(), r.center, "다시 확인", "다시 확인", [this] { model_.readLumenId(); });
    }

    const double center = group("등록한 얼굴");
    if (faces)
        form_.link(scroll_, right(), center, "인식 테스트", "인식 테스트",
                   ready ? Action([this] { host_.scan(LumenIdScan::Kind::Test, {}); }) : Action{});
    for (const auto &profile : id.profiles) {
        const std::string label = profile.label.empty() ? "이름 없는 얼굴" : profile.label;
        const bool worn = label.find("안경") != std::string::npos;
        r = row(label, profile.summary(), 40, worn ? glasses() : symbol("person.crop.circle"));
        // A face without an id can only be deleted together with all others
        form_.link(scroll_, right(), r.center, label, "삭제",
                   busy || profile.id.empty() ? Action{} : Action([this, label, id = profile.id] {
                       host_.ask("‘" + label + "’을 삭제할까요?\n이 얼굴로는 더 이상 잠금을 풀 수 없어요.", "삭제",
                                 [this, id] { model_.deleteLumenId(id); });
                   }), t.danger);
    }
    if (!faces) row(id.known ? "아직 등록한 얼굴이 없어요" : "등록한 얼굴을 불러오고 있어요");
    y_ += 12;
    const double half = (width_ - 12) / 2;
    const std::string enroll = faces ? "다른 외모 추가" : "얼굴 등록";
    form_.filled(scroll_, {left_, y_, half, 44}, enroll, enroll,
                 ready ? Action([this] { host_.scan(LumenIdScan::Kind::Enroll, {}); }) : Action{});
    form_.glassy(scroll_, {left_ + half + 12, y_, half, 44}, "안경 쓴 모습 추가", "안경 쓴 모습 추가",
                 ready ? Action([this] {
                     host_.scan(LumenIdScan::Kind::Enroll, glassesLabel(model_.lumenId.profiles));
                 }) : Action{});
    y_ += 44;
    if (id.profiles.size() > 1) {
        y_ += 8;
        const auto count = std::to_string(id.profiles.size());
        r = row("모든 얼굴 삭제", "등록한 얼굴 " + count + "개를 한꺼번에 지워요", 72);
        form_.link(scroll_, right(), r.center, "모든 얼굴 삭제", "모두 삭제", busy ? Action{} : Action([this, count] {
            host_.ask("등록한 얼굴 " + count + "개를 모두 삭제할까요?\n다시 등록할 때까지 암호로만 잠금을 풀 수 있어요.", "모두 삭제",
                      [this] { model_.deleteEveryLumenId(); });
        }), t.danger);
    }
    if (!id.cameraName.empty()) {
        group("장치");
        facts({{"카메라", id.cameraName}, {"인식 모델", id.modelsReady ? "준비됨" : "준비되지 않음"}});
    }
}

void Page::battery() {
    using Status = os_services::BatteryState::Status;
    const auto &t = form_.colors;
    const auto &battery = model_.battery();
    if (!battery.available) {
        row("배터리가 없는 컴퓨터예요", battery.onAcPower ? "전원에 연결되어 있어요" : "", 0, symbol("battery.0"));
    } else {
        const std::string state = battery.status == Status::Charging ? "충전 중" :
                                  battery.status == Status::Full ? "충전 완료" :
                                  battery.onAcPower ? "전원 연결됨" : "배터리 사용 중";
        // The service's own reading of energy and power. Without one, nothing is said.
        const auto minutes = battery.status == Status::Full ? std::nullopt : battery.minutesLeft();
        const std::string left = minutes ? (battery.charging() ? "완충까지 약 " : "약 ") + duration(*minutes) +
                                           (battery.charging() ? "" : " 남음") : "";
        const double figure = textWidth("100%", type::result);
        form_.text(scroll_, {left_, y_}, figure, std::to_string(battery.percent) + "%", type::result, t.ink);
        const double x = left_ + textWidth(std::to_string(battery.percent) + "%", type::result) + 20;
        if (left.empty()) {
            form_.text(scroll_, {x, y_ + 14}, right() - x, state, type::name, t.ink);
        } else {
            form_.text(scroll_, {x, y_ + 4}, right() - x, state, type::name, t.ink);
            form_.text(scroll_, {x, y_ + 28}, right() - x, left, type::label, t.sub);
        }
        y_ += 52 + 12;
        const bool low = !battery.charging() && battery.percent <= 15;
        form_.progress(scroll_, {left_, y_, width_, 4}, battery.percent / 100., low ? t.wait : t.track);
        y_ += 4;
    }

    group("전원 프로필");
    const auto &profile = model_.system.powerProfile();
    std::vector<Choice> choices;
    for (const auto &key : profile.available) {
        if (key == "power-saver") choices.push_back({"절전", key});
        else if (key == "balanced") choices.push_back({"균형", key});
        else if (key == "performance") choices.push_back({"고성능", key});
    }
    if (choices.empty()) {
        row("전원 프로필 서비스가 응답하지 않아요");
    } else {
        y_ += 8;
        form_.segments(scroll_, {left_, y_, width_, 32}, "전원 프로필", choices, profile.active,
                       [this](auto &key) { model_.system.setPowerProfile(key); });
        y_ += 32;
    }
    if (!battery.available) return;

    group("배터리 정보");
    std::vector<std::pair<std::string, std::string>> values;
    if (battery.watts) values.emplace_back(battery.charging() ? "충전 전력" : "소비 전력", number(*battery.watts) + " W");
    if (battery.energyFullWh > 0)
        values.emplace_back("남은 용량", number(battery.energyWh) + " / " + number(battery.energyFullWh) + " Wh");
    if (battery.energyFullWh > 0 && battery.energyDesignWh > 0)
        values.emplace_back("배터리 성능", percentage(battery.energyFullWh / battery.energyDesignWh) + " · 처음 용량 " +
                                               number(battery.energyDesignWh) + " Wh");
    values.emplace_back("충전 사이클", std::to_string(battery.cycleCount) + "회");
    facts(values);
}

void Page::agent() {
    const auto &t = form_.colors;
    const auto &service = model_.agent;
    const auto &status = service.status();
    const bool online = service.online();
    row(online ? "에이전트에 연결됨" : "에이전트에 연결되지 않음",
        !online ? "서비스가 시작되면 자동으로 연결해요" :
        "실행 중인 작업 " + std::to_string(status.runningCount) + "개" +
            (status.version.empty() ? "" : " · 버전 " + status.version), 0, symbol("message.fill"), type::name);
    note(status.configError, true);

    group("실행");
    std::vector<Choice> engines{{"Claude", "claude"}, {"Codex", "codex"}};
    for (const auto &option : status.availableEngines)
        if (option != "claude" && option != "codex") engines.push_back({option, option});
    segmentRow("기본 엔진", "새 작업을 맡을 엔진이에요", std::min(width_ - 180, engines.size() * 96.), engines,
               status.defaultEngine, [this](auto &engine) { model_.agent.setDefaultEngine(engine); }, online);

    group("시스템 연동");
    facts({{"브리지 도구", model_.bridgeTools < 0 ? "응답을 기다리고 있어요" : std::to_string(model_.bridgeTools) + "개"},
           {"접근성", model_.accessibility.empty() ? "확인하고 있어요" : model_.accessibility}});

    const double center = group("최근 활동");
    form_.link(scroll_, right(), center, "최근 활동", model_.auditLoading ? "불러오는 중" : "새로고침",
               online && !model_.auditLoading ? Action([this] { model_.loadAudit(); }) : Action{});
    if (!online || model_.audit.empty()) {
        row(!online ? "연결되면 활동을 보여 드려요" : model_.auditLoading ? "기록을 가져오고 있어요" :
            model_.auditStatus.empty() ? "아직 기록된 활동이 없어요" : model_.auditStatus);
        return;
    }
    for (const auto &entry : model_.audit) {
        const auto r = row(entry.action, entry.detail, 140);
        form_.text(scroll_, {right() - 140, r.center - 20}, 140,
                   !entry.ok ? "결과 미확정" : *entry.ok ? "성공" : "실패", type::label,
                   entry.ok == false ? t.danger : t.ink, TextAlignment::Right);
        form_.text(scroll_, {right() - 140, r.center + 2}, 140, entry.time, type::meta, t.sub, TextAlignment::Right);
    }
}

void Page::about() {
    const auto &t = form_.colors;
    const std::string product = model_.machine.empty() ? "" : shortModelName(model_.machine.front().second);
    row(product.empty() ? "이 컴퓨터" : product, model_.displaySummary(), 0, symbol("laptopcomputer"), type::name);

    const double center = group("기기 정보");
    std::string all;
    for (const auto &[name, value] : model_.machine) all += name + ": " + value + "\n";
    form_.link(scroll_, right(), center, "정보 복사", "복사", [this, all] { model_.copy(all); });
    facts(model_.machine);
    note(model_.copyStatus);

    group("세션과 전원");
    y_ += 8;
    constexpr double gap = 8;
    const double w = (width_ - 4 * gap) / 5;
    double x = left_;
    const auto action = [&](const std::string &name, Action apply, bool twice) {
        const bool armed = pending_ == name;
        auto button = form_.glassy(scroll_, {x, y_, w, 44}, name, armed ? "한 번 더" : name,
                                   twice ? Action([this, name, apply] { confirm(name, apply); }) : apply, {},
                                   armed ? t.danger : t.ink);
        if (armed) form_.targets.add("한 번 더 눌러 " + name, button);
        x += w + gap;
    };
    action("잠금", [this] { model_.system.lockScreen(); }, false);
    action("절전", [this] { model_.system.suspend(); }, false);
    action("로그아웃", [this] { model_.system.logOut(); }, true);
    action("다시 시작", [this] { model_.system.reboot(); }, true);
    action("종료", [this] { model_.system.powerOff(); }, true);
    y_ += 44;
    // The line is always there, so that asking moves nothing
    y_ += 12;
    form_.text(scroll_, {left_, y_}, width_, pending_.empty() ? "로그아웃, 다시 시작, 종료는 한 번 더 물어봐요" :
               "저장하지 않은 작업은 사라져요. 한 번 더 누르면 바로 실행해요", type::label, pending_.empty() ? t.sub : t.danger);
    y_ += type::label.line;
}
} // namespace settings
