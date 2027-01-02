#include "Pages.h"
#include "os_shell/compact.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace settings {
namespace {
constexpr int kCatchUpMs = 50;

std::string percentage(double fraction) { return std::to_string(std::lround(fraction * 100)) + "%"; }

std::string number(double value, int places = 1) {
    char buffer[32];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed, places);
    return {buffer, r.ptr};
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

std::string batteryState(const os_services::BatteryState &battery) {
    using Status = os_services::BatteryState::Status;
    return battery.status == Status::Charging ? "충전 중" : battery.status == Status::Full ? "충전 완료" :
           battery.onAcPower ? "전원 연결됨" : "배터리 사용 중";
}

const char *layoutName(const std::string &layout) {
    return layout == "scrolling" ? "가로 스크롤" : layout == "dwindle" ? "타일 분할" : layout == "monocle" ? "한 창씩" : "";
}
} // namespace

Page::Page(Model &model, Section section, Host host) : model_(model), section_(section), host_(std::move(host)) {}

Page::~Page() { model_.cancel(confirmTimer_); }

void Page::viewDidLoad() {
    cards_ = Cards::create();
    view()->addSubview(cards_->view());
}

void Page::refresh() {
    if (isViewLoaded()) view()->setNeedsLayout();
}

void Page::scrollBy(double points) {
    if (!cards_) return;
    const auto &list = cards_->view();
    const double y = std::clamp(list->contentOffset().y + points, list->minimumContentOffset().y,
                                std::max(list->minimumContentOffset().y, list->maximumContentOffset().y));
    list->setContentOffset({0, y}, true);
}

void Page::moveFocus(int step) {
    form_.moveFocus(step, [this](const Node &box) { cards_->reveal(box); });
}

void Page::printTargets(const Node &window) const {
    form_.targets.print(window, [&](const Node &view, ipr::Point point) { return cards_->locate(view, point, window); });
}

void Page::confirm(std::string key, Action apply) {
    const auto version = ++confirmation_;
    model_.cancel(std::exchange(confirmTimer_, 0));
    if (pending_ == key) {
        pending_.clear();
        apply();
    } else {
        pending_ = std::move(key);
        auto weak = std::weak_ptr(std::static_pointer_cast<Page>(shared_from_this()));
        confirmTimer_ = model_.after(4000, [weak, version] {
            if (auto page = weak.lock(); page && page->confirmation_ == version) {
                page->confirmTimer_ = 0;
                page->pending_.clear();
                page->refresh();
            }
        });
    }
    refresh();
}

void Page::viewWillLayoutSubviews() {
    const auto size = view()->bounds().size;
    if (size.width < 300 || size.height < 160) return;
    // The list keeps 8 on both sides of its cards, a card 16 on both sides of what is on it.
    cards_->view()->setFrame({16, 0, size.width - 32, size.height});
    inner_ = size.width - 48 - 32;
    form_.begin(Theme(model_.dark()));
    cards_->begin(form_.colors);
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
    // A service may add or take away a row at any time. Not from under a finger: the press would be lost.
    if (form_.isHeld() && cards_->movesRows()) {
        form_.finish(true);
        cards_->postpone();
        catchUp();
        return;
    }
    form_.finish();
    cards_->commit();
}

// Lays the page out again until nothing is held any more
void Page::catchUp() {
    if (std::exchange(catchingUp_, true)) return;
    model_.after(kCatchUpMs, [weak = std::weak_ptr(std::static_pointer_cast<Page>(shared_from_this()))] {
        const auto page = weak.lock();
        if (!page) return;
        page->catchingUp_ = false;
        page->refresh();
    });
}

std::string Page::summary() const {
    switch (section_) {
        case Section::Display: return model_.displaySummary();
        case Section::Windows: return layoutName(model_.hyprland.layout());
        case Section::Network: {
            const auto &net = model_.system.network();
            return !net.available ? "" : !net.wifiEnabled ? "꺼짐" : net.ssid.empty() ? "연결 안 됨" : net.ssid;
        }
        case Section::Bluetooth: {
            const auto &radio = model_.system.bluetooth();
            if (!radio.available) return "";
            const auto count = std::ranges::count_if(radio.devices, [](const auto &d) { return d.connected; });
            return !radio.powered ? "꺼짐" : count ? "기기 " + std::to_string(count) + "개 연결됨" : "켜짐";
        }
        case Section::Sound: {
            const auto &audio = model_.audio();
            return !audio.available ? "" : audio.muted ? "음소거" : percentage(audio.volume);
        }
        case Section::Trackpad:
            return model_.inputs && model_.inputs->pointerSpeed ? number(*model_.inputs->pointerSpeed, 2) + "배" : "";
        case Section::Keyboard:
            return !model_.ime().running ? "" : model_.ime().mode == "hangul" ? "한글" : "영문";
        case Section::LumenId: return !model_.lumenId.known ? "" : model_.lumenId.enabled ? "켜짐" : "꺼짐";
        case Section::Battery:
            return model_.battery().available ? std::to_string(model_.battery().percent) + "%" : "";
        case Section::Agent: return model_.agent.online() ? "연결됨" : "연결 안 됨";
        case Section::About: return model_.machine.empty() ? "" : shortModelName(model_.machine.front().second);
    }
    return "";
}

// ---- Rows ----

void Page::switchRow(const char *icon, const std::string &name, const std::string &caption, std::optional<bool> on,
                     std::function<void(bool)> change, bool enabled, const std::string &target) {
    // What is not known is not "off"
    const auto box = cards_->row({name, on ? caption : "지금 값을 아직 확인하지 못했어요", symbol(icon, 13.5), {os_shell::CompactSwitch::kWidth, 20}});
    form_.toggle(box, os_shell::CompactSwitch::kWidth, 10, target.empty() ? name : target, on.value_or(false), std::move(change),
                 enabled && on.has_value());
}

void Page::segmentRow(const char *icon, const std::string &name, const std::string &caption, double width,
                      const std::vector<Choice> &choices, const std::string &value,
                      std::function<void(const std::string &)> change, bool enabled, const std::string &target) {
    const double w = room(width, 96);
    const auto box = cards_->row({name, caption, symbol(icon, 13.5), {w, 28}});
    form_.segments(box, {0, 0, w, 28}, target.empty() ? name : target, choices, value, std::move(change), enabled);
}

void Page::buttonRow(const Row &row, const std::string &target, const std::string &title, Action action) {
    Row wide = row;
    wide.box = {textWidth(title, type::strong) + 24, 32};
    const auto box = cards_->row(wide);
    form_.button(box, wide.box.width, 16, target, title, std::move(action));
}

void Page::valueRow(const char *icon, const std::string &name, const std::string &value) {
    const std::string text = value.empty() ? "알 수 없어요" : value;
    const double w = textWidth(text, type::label) + 2;
    // What does not fit beside its name goes under it, in as many lines as it takes
    if (w > inner_ - kIconColumn - kIconGap - 8 - textWidth(name, type::control) - 12) {
        cards_->row({name, text, symbol(icon, 13.5)});
        return;
    }
    const auto box = cards_->row({name, "", symbol(icon, 13.5), {w, type::label.line}});
    form_.text(box, {0, 0}, w, text, type::label, form_.colors.sub, TextAlignment::Right);
}

Node Page::groupWithButton(const std::string &title, const std::string &target, const std::string &button,
                           Action action) {
    const double w = textWidth(button, type::strong) + 24 + 32;
    const auto box = cards_->group(title, {w, 36});
    form_.grey(box, {32, 4.5, w - 32, 26}, target, button, std::move(action));
    return box;
}

void Page::note(const std::string &message, bool warning) {
    cards_->note(message, warning ? symbol("exclamationmark.triangle", 12) : Picture{});
}

// ---- Screen ----

void Page::display() {
    const auto &t = form_.colors;
    const auto brightness = model_.brightness();
    cards_->group("밝기");
    const double w = room(330, 76), figure = 44;
    const auto box = cards_->row({"화면 밝기", brightness.available ? "" : "밝기를 조절할 수 없는 화면이에요", symbol("sun.max", 13.5),
                                  brightness.available ? ipr::Size{w, 28} : ipr::Size{}});
    if (box) {
        form_.slider(box, {0, 0, w - figure - 4, 28}, "화면 밝기", brightness.value,
                     [this](double value) { model_.setBrightness(value); }, true, true, "sun.min.fill", "sun.max.fill");
        // The exact number opens the wheel
        form_.button(box, w + 10, 14, "화면 밝기 값", percentage(brightness.value), host_.pickBrightness, true);
    }

    cards_->group("모양");
    segmentRow("circle.lefthalf.filled", "테마", t.dark ? "지금은 다크로 보고 있어요" : "지금은 스탠다드로 보고 있어요", 152,
               {{"스탠다드", "light"}, {"다크", "dark"}}, t.dark ? "dark" : "light",
               [this](auto &choice) { model_.setDark(choice == "dark"); });
    // Words that fit beside the slider in the smallest window, so that it lines up with the one for brightness
    const double tint = model_.glassTint();
    const auto shown = std::lround(tint * 100);
    const auto glass = cards_->row({"리퀴드 글라스", shown < 25 ? "맑고 투명해요" : shown > 75 ? "짙고 또렷해요" : "표준 유리예요",
                                    symbol("drop.halffull", 13.5), {w, 28}});
    // A drop is narrower than a sun. Both tracks begin and end at the same place
    static const auto spare = [](const char *sun, const char *drop) {
        return symbol(sun, 14)->size().width - symbol(drop, 14)->size().width;
    };
    static const double left = spare("sun.min.fill", "drop"), right = spare("sun.max.fill", "drop.fill");
    form_.slider(glass, {left, 0, w - figure - 4 - left - right, 28}, "리퀴드 글라스", tint,
                 [this](double value) { model_.setGlassTint(value); }, true, true, "drop", "drop.fill");
    // The number goes back to the default
    form_.button(glass, w + 10, 14, "리퀴드 글라스 값", percentage(tint), [this] { model_.setGlassTint(kDefaultGlassTint); }, true);

    cards_->group("작업 표시줄");
    const auto &prefs = model_.barPrefs();
    segmentRow("dock.rectangle", "위치", prefs.edge == "top" ? "화면 위쪽에 있어요" : prefs.edge == "left" ? "화면 왼쪽에 있어요" :
               prefs.edge == "right" ? "화면 오른쪽에 있어요" : "화면 아래쪽에 있어요", 228,
               {{"상단", "top"}, {"하단", "bottom"}, {"좌측", "left"}, {"우측", "right"}}, prefs.edge,
               [this](auto &edge) { model_.setBarEdge(edge); });
    switchRow("eye.slash", "자동 숨김", "창이 작업 표시줄에 닿으면 자동으로 숨겨요", prefs.autoHide,
              [this](bool hidden) { model_.setBarAutoHide(hidden); });

    if (!model_.fontName.empty()) {
        cards_->group("글꼴");
        valueRow("textformat", "시스템 글꼴", model_.fontName);
    }
}

void Page::windows() {
    const auto &layout = model_.hyprland.layout();
    cards_->group("배치");
    segmentRow("rectangle.split.3x1", "레이아웃", layout == "scrolling" ? "창을 가로로 나열하고 좌우로 이동해요" :
               layout == "dwindle" ? "새 창이 열릴 때마다 화면을 나눠요" :
               layout == "monocle" ? "한 번에 하나의 창을 넓게 표시해요" : "지금 레이아웃을 확인하고 있어요", 246,
               {{"가로 스크롤", "scrolling"}, {"타일 분할", "dwindle"}, {"한 창씩", "monocle"}}, layout,
               [this](auto &next) { model_.setLayout(next); }, true, "기본 레이아웃");

    cards_->group("창 버튼");
    segmentRow("macwindow", "위치", "최소화, 최대화, 닫기", 172, {{"왼쪽 위", "left"}, {"오른쪽 위", "right"}},
               model_.barPrefs().windowControlsCorner, [this](auto &side) { model_.setWindowControlsCorner(side); }, true,
               "창 버튼 위치");

    cards_->group("이동과 크기 조절");
    switchRow("rectangle.on.rectangle", "창 스냅", "창을 화면 가장자리로 끌면 크기를 맞춰요", model_.snap,
              [this](bool on) { model_.setSnap(on); });
    switchRow("arrow.up.left.and.arrow.down.right", "테두리 드래그 리사이즈", "창 테두리를 끌어 크기를 바꿔요", model_.resizeOnBorder,
              [this](bool on) { model_.setResizeOnBorder(on); });
    note(model_.windowsStatus);
}

// ---- Connections ----

void Page::network() {
    const auto &net = model_.system.network();
    const bool on = net.available && net.wifiEnabled;
    cards_->group("무선 연결");
    switchRow(on ? "wifi" : "wifi.slash", "Wi-Fi", !net.available ? "이 컴퓨터에서 무선 장치를 찾지 못했어요" :
              on ? "켜져 있어요" : "꺼져 있어요", on, [this](bool value) { model_.system.setWifiEnabled(value); }, net.available);
    if (!on) {
        if (net.available) note("Wi-Fi를 켜면 주변 네트워크를 찾아요");
        return;
    }
    Model::Wifi current{net.ssid, net.signal};
    for (const auto &item : model_.networks) if (item.connected) current = item;
    if (current.ssid.empty()) cards_->row({"연결된 네트워크가 없어요", "", symbol("link", 13.5)});
    else cards_->row({current.ssid, "연결됨 · 신호 " + std::to_string(current.signal) + "%", symbol("checkmark", 13.5)});
    note(model_.wifiStatus);

    const bool looking = model_.scanning || model_.rescanning;
    const auto head = groupWithButton("주변 네트워크", "주변 네트워크", looking ? "찾는 중" : "새로고침",
                                      looking ? Action{} : Action([this] { model_.scanWifi(true); }));
    form_.busy(head, {12, 17.5}, looking);
    size_t others = 0;
    for (const auto &item : model_.networks) {
        if (item.connected) continue;
        ++others;
        const bool busy = model_.wifiTarget == item.ssid;
        const std::string kind = item.saved ? "저장됨" : item.secured ? "암호 필요" : "공개";
        buttonRow({item.ssid, kind + " · 신호 " + std::to_string(item.signal) + "%",
                   symbol(item.secured && !item.saved ? "lock" : "wifi", 13.5)}, item.ssid, busy ? "연결 중" : "연결",
                  model_.wifiTarget.empty() ? Action([this, item] { model_.connectWifi(item); }) : Action{});
    }
    if (!others)
        cards_->row({looking || !model_.networksKnown ? "주변 네트워크를 찾고 있어요" : "다른 네트워크가 없어요", "",
                     symbol("magnifyingglass", 13.5)});
}

void Page::bluetooth() {
    const auto &radio = model_.system.bluetooth();
    const bool on = radio.available && radio.powered;
    cards_->group("무선 연결");
    switchRow("bluetooth", "블루투스", !radio.available ? "이 컴퓨터에서 블루투스 장치를 찾지 못했어요" :
              on ? "켜져 있어요" : "꺼져 있어요", on, [this](bool value) { model_.system.setBluetoothEnabled(value); },
              radio.available);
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
            const auto *sound = connected ? model_.soundOf(device.address) : nullptr;
            if (const auto *codec = sound ? sound->active() : nullptr) state += " · " + codec->name;
            if (device.battery >= 0) state += " · 배터리 " + std::to_string(device.battery) + "%";
            // Only this row waits, not the list
            const bool busy = model_.bluetoothBusy.contains(device.address);
            buttonRow({.title = name, .detail = state, .icon = symbol(glyph, 13.5), .key = device.address}, name,
                      busy ? "기다리는 중" : connected ? "연결 해제" : "연결",
                      busy ? Action{} : Action([this, device] { model_.toggleBluetoothDevice(device); }));
        }
    };
    const auto connected = std::ranges::count_if(radio.devices, [](const auto &d) { return d.connected; });
    cards_->group("연결된 기기");
    if (connected) list(true);
    else cards_->row({"연결된 기기가 없어요", "", symbol("link", 13.5)});
    for (const auto &device : radio.devices) {
        const auto *sound = device.connected ? model_.soundOf(device.address) : nullptr;
        if (sound) codecs(device.name.empty() ? device.address : device.name, *sound);
    }
    if (size_t(connected) < radio.devices.size()) {
        cards_->group("페어링한 기기");
        list(false);
    }
}

// What a device can be sent its sound with. With a single way there is nothing to choose.
void Page::codecs(const std::string &device, const BluetoothSound &sound) {
    if (sound.codecs.size() < 2) return;
    cards_->group(device + " 오디오 코덱");
    for (const auto &codec : sound.codecs) {
        const bool busy = model_.codecTarget == codec.profile;
        const bool free = model_.codecTarget.empty() && !codec.active;
        buttonRow({.title = codec.name, .detail = codec.detail,
                   .icon = symbol(codec.active ? "checkmark" : codec.call ? "mic" : "speaker.wave.2", 13.5),
                   .key = sound.card + "/" + codec.name}, "코덱/" + codec.name,
                  busy ? "바꾸는 중" : codec.active ? "사용 중" : "사용",
                  free ? Action([this, sound, codec] { model_.setBluetoothCodec(sound, codec); }) : Action{});
    }
}

void Page::sound() {
    const auto &t = form_.colors;
    const auto &audio = model_.audio();
    const char *missing = "연결된 장치를 찾지 못했어요";
    const auto figure = [&](const Node &box, double value) {
        const auto size = box->bounds().size;
        form_.text(box, {size.width - 8 - 44, (size.height - 18) / 2}, 44, percentage(value), type::strong, t.ink,
                   TextAlignment::Right);
    };
    cards_->group("출력");
    const double w = room(330, 84);
    auto box = cards_->row({"출력 음량", !audio.available ? missing : audio.muted ? "음소거되어 있어요" : "기본 출력 장치",
                            symbol("speaker.wave.2", 13.5), audio.available ? ipr::Size{w, 28} : ipr::Size{}});
    if (box) {
        form_.slider(box, {0, 0, w - 48, 28}, "출력 음량", audio.volume,
                     [this](double value) { model_.sound().setVolume(value); }, true, true, "speaker.fill",
                     "speaker.wave.3.fill");
        figure(box, audio.volume);
    }
    switchRow("speaker.slash", "음소거", "출력 장치의 소리를 꺼요", audio.muted, [this](bool) { model_.sound().toggleMute(); },
              audio.available);

    cards_->group("마이크");
    box = cards_->row({"입력 음량", !audio.microphoneAvailable ? missing :
                       audio.microphoneMuted ? "음소거되어 있어요" : "기본 입력 장치", symbol("mic", 13.5),
                       audio.microphoneAvailable ? ipr::Size{44, 18} : ipr::Size{}});
    if (box) figure(box, audio.microphoneVolume);
    switchRow("mic.slash.fill", "마이크 음소거", "모든 앱에서 소리 입력을 막아요", audio.microphoneMuted,
              [this](bool) { model_.sound().toggleMicrophoneMute(); }, audio.microphoneAvailable);
}

// ---- Input ----

void Page::trackpad() {
    const auto &t = form_.colors;
    const auto config = model_.inputs.value_or(InputsConfig{});
    const auto speed = [&](const char *icon, const char *name, InputKey key, std::optional<double> value, double low,
                           double high) {
        const double w = room(296, 84);
        const auto box = cards_->row({name, "오른쪽으로 갈수록 빨라요", symbol(icon, 13.5), {w, 28}});
        form_.slider(box, {0, 0, w - 58, 28}, name, (value.value_or(1.) - low) / (high - low),
                     [this, key, low, high](double at) {
                         model_.setInput(key, number(std::round((low + at * (high - low)) * 20) / 20, 2));
                     }, value.has_value(), false);
        form_.text(box, {w - 54, 5}, 54, value ? number(*value, 2) + "배" : "값 없음", type::strong, t.ink,
                   TextAlignment::Right);
    };
    cards_->group("속도");
    speed("location", "포인터 속도", InputKey::PointerSpeed, config.pointerSpeed, .6, 1.6);
    speed("arrow.up.arrow.down", "스크롤 속도", InputKey::ScrollSpeed, config.scrollSpeed, .5, 2.);
    cards_->group("드래그");
    switchRow("hand.tap", "3손가락 드래그", "세 손가락으로 쓸어 창이나 항목을 옮겨요", config.drag3fg,
              [this](bool on) { model_.setInput(InputKey::Drag3fg, on ? "1" : "0"); });
    switchRow("2.circle", "탭 앤 드래그", "두 번 탭한 뒤 손가락을 떼지 않고 움직여요", config.tapAndDrag,
              [this](bool on) { model_.setInput(InputKey::TapAndDrag, on ? "true" : "false"); });
    note(model_.inputs ? model_.inputsStatus : "트랙패드 설정 파일을 찾지 못했어요", !model_.inputs);
}

void Page::keyboard() {
    const auto &ime = model_.ime();
    const auto config = model_.inputs.value_or(InputsConfig{});
    cards_->group("한울 입력기");
    buttonRow({.title = !ime.running ? "실행되지 않았어요" : ime.mode == "hangul" ? "한글 입력 중" : "영문 입력 중",
               .icon = symbol("globe", 13.5), .key = "mode"}, "한/영 전환", "한/영 전환",
              ime.running ? Action([this] { model_.system.toggleIme(); }) : Action{});
    switchRow("play.circle", "자동 시작", "로그인하면 한울 입력기를 실행해요",
              model_.imeKnown ? std::optional(model_.imeEnabled) : std::nullopt,
              [this](bool enabled) { model_.setImeEnabled(enabled); });
    buttonRow({"입력기 서비스", !model_.imeStatus.empty() ? model_.imeStatus : !model_.imeKnown ? "상태를 확인하고 있어요" :
               model_.imeActive ? "실행 중이에요" : "멈춰 있어요", symbol("gearshape", 13.5)}, "다시 시작",
              model_.imeRestarting ? "시작 중" : "다시 시작",
              model_.imeRestarting ? Action{} : Action([this] { model_.restartIme(); }));

    cards_->group("키 반복");
    const auto repeat = [&](const char *icon, const std::string &name, InputKey key, std::optional<int> now,
                            const char *unit, const char *before, std::array<int, 3> values) {
        const auto label = [&](int value) { return before + std::to_string(value) + unit; };
        std::vector<Choice> choices;
        for (int value : values) choices.push_back({label(value), std::to_string(value)});
        segmentRow(icon, name, now ? "지금 " + label(*now) : "설정 파일에 값이 없어요", 234, choices,
                   now ? std::to_string(*now) : "", [this, key](auto &value) { model_.setInput(key, value); },
                   now.has_value());
    };
    repeat("timer", "반복 시작까지", InputKey::RepeatDelay, config.repeatDelay, "ms", "", {250, 350, 500});
    repeat("repeat", "반복 속도", InputKey::RepeatRate, config.repeatRate, "회", "초당 ", {20, 31, 40});
    note(model_.inputs ? model_.inputsStatus : "키보드 설정 파일을 찾지 못했어요", !model_.inputs);
}

// ---- This machine ----

void Page::lumen() {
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
    cards_->group("잠금 해제");
    switchRow("viewfinder", "얼굴로 잠금 해제", status, id.enabled, [this](bool on) { model_.setLumenIdEnabled(on); },
              settable, "Lumen ID 사용");
    switchRow("lock.open", "인식 후 바로 열기", id.autoDismiss ? "얼굴을 인식하면 바로 잠금이 풀려요" :
              "인식한 뒤 키를 누르면 잠금이 풀려요", id.autoDismiss, [this](bool on) { model_.setLumenIdAutoDismiss(on); },
              settable, "즉시 잠금 해제");
    if (id.known && !id.ready())
        buttonRow({"장치 상태", "연결을 고친 뒤 다시 확인해 주세요", symbol("exclamationmark.triangle", 13.5)}, "다시 확인",
                  "다시 확인", [this] { model_.readLumenId(); });
    note(model_.lumenIdStatus);

    if (faces)
        groupWithButton("등록한 얼굴", "인식 테스트", "인식 테스트",
                        ready ? Action([this] { host_.scan(LumenIdScan::Kind::Test, {}); }) : Action{});
    else cards_->group("등록한 얼굴");
    for (const auto &profile : id.profiles) {
        const std::string label = profile.label.empty() ? "이름 없는 얼굴" : profile.label;
        const bool worn = label.find("안경") != std::string::npos;
        // A face without an id can only be deleted together with all others
        buttonRow({.title = label, .detail = profile.summary(), .icon = worn ? glasses() : symbol("person.crop.circle", 13.5),
                   .key = "face/" + profile.id}, label, "삭제",
                  busy || profile.id.empty() ? Action{} : Action([this, label, id = profile.id] {
                      host_.ask("‘" + label + "’을 삭제할까요?\n이 얼굴로는 더 이상 잠금을 풀 수 없어요.", "삭제",
                                [this, id] { model_.deleteLumenId(id); });
                  }));
    }
    if (!faces)
        cards_->row({id.known ? "아직 등록한 얼굴이 없어요" : "등록한 얼굴을 불러오고 있어요", "", symbol("person.crop.circle", 13.5)});
    if (id.profiles.size() > 1) {
        const auto count = std::to_string(id.profiles.size());
        buttonRow({"모든 얼굴 삭제", "등록한 얼굴 " + count + "개를 한꺼번에 지워요", symbol("trash", 13.5)}, "모든 얼굴 삭제",
                  "모두 삭제", busy ? Action{} : Action([this, count] {
                      host_.ask("등록한 얼굴 " + count + "개를 모두 삭제할까요?\n다시 등록할 때까지 암호로만 잠금을 풀 수 있어요.",
                                "모두 삭제", [this] { model_.deleteEveryLumenId(); });
                  }));
    }

    cards_->group("얼굴 추가");
    const std::string enroll = faces ? "다른 외모 추가" : "얼굴 등록";
    const double w = textWidth("등록", type::strong) + 30;
    const auto box = cards_->row({.title = enroll, .detail = faces ? "모습이 많이 달라졌을 때 함께 등록해요" :
                                  "카메라를 보며 고개를 천천히 움직여요", .icon = symbol("plus.circle", 13.5), .box = {w, 32},
                                  .key = "enroll"});
    form_.filled(box, {0, 2, w, 28}, enroll, "등록",
                 ready ? Action([this] { host_.scan(LumenIdScan::Kind::Enroll, {}); }) : Action{});
    const auto worn = cards_->row({"안경 쓴 모습 추가", "안경을 쓰고도 알아볼 수 있게 해요", glasses(), {w, 32}});
    form_.grey(worn, {0, 2, w, 28}, "안경 쓴 모습 추가", "등록", ready ? Action([this] {
        host_.scan(LumenIdScan::Kind::Enroll, glassesLabel(model_.lumenId.profiles));
    }) : Action{});

    if (!id.cameraName.empty()) {
        cards_->group("장치");
        valueRow("camera", "카메라", id.cameraName);
        valueRow("cpu", "인식 모델", id.modelsReady ? "준비됨" : "준비되지 않음");
    }
}

void Page::battery() {
    using Status = os_services::BatteryState::Status;
    const auto &battery = model_.battery();
    cards_->group("상태");
    if (!battery.available) {
        cards_->row({"배터리가 없는 컴퓨터예요", battery.onAcPower ? "전원에 연결되어 있어요" : "", symbol("battery.0", 13.5)});
    } else {
        // The service's own reading of energy and power. Without one, nothing is said.
        const auto minutes = battery.status == Status::Full ? std::nullopt : battery.minutesLeft();
        const std::string left = minutes ? (battery.charging() ? "완충까지 약 " : "약 ") + duration(*minutes) +
                                           (battery.charging() ? "" : " 남음") : "";
        const bool low = !battery.charging() && battery.percent <= 15;
        const char *glyph = battery.charging() ? "battery.100.bolt" : low ? "battery.0" : battery.percent < 38 ? "battery.25" :
                            battery.percent < 63 ? "battery.50" : battery.percent < 88 ? "battery.75" : "battery.100";
        const double w = room(260, 110);
        const auto box = cards_->row({.title = batteryState(battery), .detail = low ? "배터리가 얼마 남지 않았어요" +
                                      (left.empty() ? "" : ", " + left) : left, .icon = symbol(glyph, 13.5), .box = {w, 21},
                                      .key = "level"});
        form_.progress(box, {0, 8.5, w - 54, 4}, battery.percent / 100.);
        form_.text(box, {w - 46, 0}, 46, std::to_string(battery.percent) + "%", type::name, form_.colors.ink,
                   TextAlignment::Right);
    }

    cards_->group("전원");
    const auto &profile = model_.system.powerProfile();
    std::vector<Choice> choices;
    for (const auto &key : profile.available) {
        if (key == "power-saver") choices.push_back({"절전", key});
        else if (key == "balanced") choices.push_back({"균형", key});
        else if (key == "performance") choices.push_back({"고성능", key});
    }
    if (choices.empty()) {
        cards_->row({"전원 프로필", "전원 프로필 서비스가 응답하지 않아요", symbol("bolt", 13.5)});
    } else {
        segmentRow("bolt", "전원 프로필", profile.active == "power-saver" ? "배터리를 오래 쓰도록 아껴요" :
                   profile.active == "performance" ? "전력을 더 써서 빠르게 움직여요" : "성능과 사용 시간을 고르게 맞춰요", 216,
                   choices, profile.active, [this](auto &key) { model_.system.setPowerProfile(key); });
    }
    if (!battery.available) return;

    cards_->group("배터리 정보");
    if (battery.watts)
        valueRow("bolt.fill", battery.charging() ? "충전 전력" : "소비 전력", number(*battery.watts) + " W");
    if (battery.energyFullWh > 0)
        valueRow("battery.50", "남은 용량", number(battery.energyWh) + " / " + number(battery.energyFullWh) + " Wh");
    if (battery.energyFullWh > 0 && battery.energyDesignWh > 0)
        valueRow("heart", "배터리 성능", percentage(battery.energyFullWh / battery.energyDesignWh) + ", 처음 용량 " +
                                       number(battery.energyDesignWh) + " Wh");
    valueRow("repeat", "충전 사이클", std::to_string(battery.cycleCount) + "회");
}

void Page::agent() {
    const auto &t = form_.colors;
    const auto &service = model_.agent;
    const auto &status = service.status();
    const bool online = service.online();
    cards_->group("에이전트");
    cards_->row({online ? "에이전트에 연결됨" : "에이전트에 연결되지 않음", !online ? "서비스가 시작되면 자동으로 연결해요" :
                 "실행 중인 작업 " + std::to_string(status.runningCount) + "개" +
                     (status.version.empty() ? "" : " · 버전 " + status.version), symbol("message", 13.5)});
    std::vector<Choice> engines{{"Claude", "claude"}, {"Codex", "codex"}};
    for (const auto &option : status.availableEngines)
        if (option != "claude" && option != "codex") engines.push_back({option, option});
    segmentRow("sparkle", "기본 엔진", "새 작업을 맡을 엔진이에요", engines.size() * 84., engines, status.defaultEngine,
               [this](auto &engine) { model_.agent.setDefaultEngine(engine); }, online);
    note(status.configError, true);

    cards_->group("시스템 연동");
    valueRow("switch.2", "브리지 도구", model_.bridgeTools < 0 ? "응답을 기다리고 있어요" :
             std::to_string(model_.bridgeTools) + "개");
    valueRow("accessibility", "접근성", model_.accessibility.empty() ? "확인하고 있어요" : model_.accessibility);

    groupWithButton("최근 활동", "최근 활동", model_.auditLoading ? "불러오는 중" : "새로고침",
                    online && !model_.auditLoading ? Action([this] { model_.loadAudit(); }) : Action{});
    if (!online || model_.audit.empty()) {
        cards_->row({!online ? "연결되면 활동을 보여 드려요" : model_.auditLoading ? "기록을 가져오고 있어요" :
                     model_.auditStatus.empty() ? "아직 기록된 활동이 없어요" : model_.auditStatus, "", symbol("clock", 13.5)});
        return;
    }
    for (const auto &entry : model_.audit) {
        const auto box = cards_->row({entry.action, entry.detail,
                                      symbol(!entry.ok ? "questionmark.circle" : *entry.ok ? "checkmark.circle" :
                                             "exclamationmark.circle", 13.5), {124, 34}});
        form_.text(box, {0, 0}, 124, !entry.ok ? "결과 미확정" : *entry.ok ? "성공" : "실패",
                   entry.ok == false ? type::strong : type::label, t.ink, TextAlignment::Right);
        form_.text(box, {0, 18}, 124, entry.time, type::meta, t.sub, TextAlignment::Right);
    }
}

void Page::about() {
    std::string all;
    for (const auto &[name, value] : model_.machine) all += name + ": " + value + "\n";
    groupWithButton("기기 정보", "정보 복사", "복사", [this, all] { model_.copy(all); });
    static const std::map<std::string_view, const char *> icons{{"모델", "laptopcomputer"}, {"운영체제", "desktopcomputer"},
                                                                {"커널", "terminal"}, {"컴포지터", "macwindow"},
                                                                {"메모리", "memorychip"}, {"디스크 (/)", "internaldrive"}};
    for (const auto &[name, value] : model_.machine) {
        const auto icon = icons.find(name);
        valueRow(icon == icons.end() ? "info.circle" : icon->second, name, value);
    }
    note(model_.copyStatus);

    cards_->group("세션과 전원");
    constexpr double gap = 8, height = 32, margin = 10;
    const double w = (inner_ - 4 * gap) / 5;
    const auto box = cards_->row({.box = {inner_, height + 2 * margin}, .key = "power"});
    double x = 0;
    const auto action = [&](const std::string &name, Action apply, bool twice) {
        const bool armed = pending_ == name;
        const ipr::Rect frame{x, margin, w, height};
        const auto press = twice ? Action([this, name, apply] { confirm(name, apply); }) : apply;
        auto button = armed ? form_.filled(box, frame, name, "한 번 더", press) : form_.grey(box, frame, name, name, press);
        if (armed) form_.targets.add("한 번 더 눌러 " + name, button);
        x += w + gap;
    };
    action("잠금", [this] { model_.system.lockScreen(); }, false);
    action("절전", [this] { model_.system.suspend(); }, false);
    action("로그아웃", [this] { model_.system.logOut(); }, true);
    action("다시 시작", [this] { model_.system.reboot(); }, true);
    action("종료", [this] { model_.system.powerOff(); }, true);
    // The line is always there, so that asking moves nothing
    note(pending_.empty() ? "로그아웃, 다시 시작, 종료는 한 번 더 물어봐요" :
         "저장하지 않은 작업은 사라져요. 한 번 더 누르면 바로 실행해요");
}
} // namespace settings
