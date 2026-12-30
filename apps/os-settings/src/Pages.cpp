#include "Pages.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>

using namespace uiui;
using namespace os_services;

namespace {
template <typename T, size_t N> std::optional<size_t> indexOf(const std::array<T, N> &values, const T &value) {
    const auto found = std::ranges::find(values, value);
    return found == values.end() ? std::nullopt : std::optional(size_t(found - values.begin()));
}

// Without this a control would restart its animation for the value it already moves to
void select(SegmentedControl &control, std::optional<size_t> index) {
    if (!control.isTracking() && control.selectedSegmentIndex() != index) {
        control.setSelectedSegmentIndex(index, control.window() != nullptr);
        showTitlesAtOnce(control);
    }
}

void turn(Switch &control, bool on) {
    if (!control.isTracking() && control.isOn() != on) control.setOn(on, control.window() != nullptr);
}

// A row for messages, hidden while there is none
void bindMessage(Page &page, Card &card, std::function<std::string()> text) {
    auto row = card.add(TextRow::create());
    page.bind([&card, row, text = std::move(text)] {
        const auto message = text();
        row->setText(message);
        card.setRowHidden(row, message.empty());
    });
}

// What a service could not do, under everything else
void addFailure(Page &page, Model &model) {
    auto card = page.addCard("");
    bindMessage(page, *card, [&model] { return model.failure; });
}

std::string percent(double value) {
    return std::to_string(std::lround(value * 100)) + "%";
}

// ---- 외관 · 화면 ----

void buildAppearance(Page &page, Model &model) {
    auto theme = page.addCard("시스템 테마", "앱, 터미널, 창 테두리, 한글 입력기까지 한 번에 바뀌어요");
    auto mode = theme->add(SettingRow::create("테마"))->addSegments({"라이트", "다크"}, 200, [&model](size_t index) {
        model.setDark(index == 1);
    });
    page.bind([&model, mode] { select(*mode, model.dark() ? 1 : 0); });

    auto screen = page.addCard("화면");
    auto brightness = screen->add(SliderRow::create("화면 밝기", "sun.min", "sun.max", 0.05f, 1));
    brightness->onChange = [&model](float value) { model.setBrightness(value); };
    page.bind([&model, brightness] {
        brightness->setRowEnabled(model.brightness().available);
        brightness->setValue(float(model.brightness().value));
    });

    auto bar = page.addCard("작업 표시줄 · 창 버튼");
    static const std::array<std::string, 4> edges{"bottom", "top", "left", "right"};
    auto edge = bar->add(SettingRow::create("작업 표시줄 위치"))
                    ->addSegments({"하단", "상단", "좌측", "우측"}, 264, [&model](size_t i) { model.setBarEdge(edges[i]); });
    auto hideRow = bar->add(SettingRow::create("작업 표시줄 자동 숨김"));
    auto hide = hideRow->addSwitch([&model](bool on) { model.setBarAutoHide(on); });
    static const std::array<std::string, 2> corners{"right", "left"};
    auto cornerRow = bar->add(SettingRow::create("창 버튼 위치"));
    auto corner = cornerRow->addSegments({"우상단 (Windows)", "좌상단 (macOS)"}, 292, [&model](size_t i) {
        model.setWindowControlsCorner(corners[i]);
    });
    page.bind([&model, edge, hideRow, hide, cornerRow, corner] {
        const auto &prefs = model.barPrefs();
        select(*edge, indexOf(edges, prefs.edge));
        turn(*hide, prefs.autoHide);
        hideRow->setHint(prefs.autoHide ? "창이 있으면 숨었다가, 화면 끝에 포인터를 대면 나타나요"
                                        : "바가 늘 보이고, 창은 바를 피해서 놓여요");
        select(*corner, indexOf(corners, prefs.windowControlsCorner));
        cornerRow->setHint(prefs.windowControlsCorner == "left" ? "창의 왼쪽 위 모서리에 포인터를 대면 나타나요"
                                                                : "창의 오른쪽 위 모서리에 포인터를 대면 나타나요");
    });

    auto display = page.addCard("디스플레이 · 글꼴");
    auto resolution = display->add(SettingRow::create("해상도 · 배율"))->addValue();
    auto font = display->add(SettingRow::create("기본 글꼴"))->addValue();
    page.bind([&model, resolution, font] {
        const auto summary = model.displaySummary();
        const std::string resText = summary.empty() ? "확인하는 중…" : summary;
        if (resolution->text() != resText) resolution->setText(resText);
        const std::string fontText = model.fontName.empty() ? Font::systemFont(14).familyName() : model.fontName;
        if (font->text() != fontText) font->setText(fontText);
    });
}

// ---- 네트워크 · 블루투스 ----

void buildNetwork(Page &page, Model &model) {
    auto wifi = page.addCard("Wi-Fi");
    auto powerRow = wifi->add(SettingRow::create("Wi-Fi"));
    auto power = powerRow->addSwitch([&model](bool on) {
        model.wifiStatus.clear();
        model.system.setWifiEnabled(on);
    });
    page.bind([&model, powerRow, power] {
        const auto &network = model.system.network();
        powerRow->setIcon(network.wifiEnabled ? "wifi" : "wifi.slash", network.wifiEnabled ? theme::accent() : theme::inkMuted());
        turn(*power, network.wifiEnabled);
        powerRow->setHint(!network.wifiEnabled    ? "꺼짐"
                          : network.ssid.empty() ? "연결된 네트워크 없음"
                                                 : "연결됨 · " + network.ssid + " · 신호 " + std::to_string(network.signal) + "%");
    });
    auto searchRow = wifi->add(SettingRow::create("주변 네트워크"));
    auto search = searchRow->addButton(
        PillButton::create("주변 네트워크 검색", [&model] { model.scanWifi(true); }, PillButton::Style::Plain, "arrow.clockwise")
    );
    page.bind([&model, searchRow, search] {
        search->setText(model.rescanning ? "찾는 중…" : "주변 네트워크 검색");
        search->setEnabled(model.system.network().wifiEnabled && !model.scanning);
        searchRow->setHint(model.rescanning ? "주변을 찾는 중이에요. 몇 초 걸려요" : "이름을 누르면 바로 연결해요");
    });
    bindMessage(page, *wifi, [&model] { return model.wifiStatus; });
    bindMessage(page, *wifi, [&model]() -> std::string {
        if (!model.system.network().wifiEnabled) return "Wi-Fi를 켜면 주변 네트워크가 보여요";
        if (!model.networks.empty()) return "";
        return model.networksKnown ? "찾은 네트워크가 없어요. 검색을 눌러 보세요" : "네트워크를 불러오는 중…";
    });
    page.bind([&model, wifi = wifi.get(), fixed = wifi->rows().size(), shown = std::vector<Model::Wifi>(),
               target = std::string()]() mutable {
        if (shown == model.networks && target == model.wifiTarget) return;
        shown = model.networks;
        target = model.wifiTarget;
        std::vector<std::shared_ptr<Row>> rows;
        for (const auto &network : shown) {
            const std::string state = target == network.ssid ? "연결 중…"
                                      : network.connected    ? "연결됨"
                                      : network.saved        ? "저장됨"
                                      : network.secured      ? "비밀번호 필요"
                                                             : "개방형";
            rows.push_back(ActionRow::create(
                network.connected ? "checkmark" : network.secured && !network.saved ? "lock" : "wifi",
                network.connected ? theme::accent() : theme::inkMuted(), network.ssid,
                state + " · " + std::to_string(network.signal) + "%", [&model, network] { model.connectWifi(network); }
            ));
        }
        wifi->replaceRows(fixed, std::move(rows));
    });

    auto bluetooth = page.addCard("블루투스");
    auto radioRow = bluetooth->add(SettingRow::create("블루투스"));
    auto radio = radioRow->addSwitch([&model](bool on) { model.system.setBluetoothEnabled(on); });
    page.bind([&model, radioRow, radio] {
        const auto &state = model.system.bluetooth();
        const auto connected = state.connectedName();
        radioRow->setIcon("bluetooth", state.powered ? theme::accent() : theme::inkMuted());
        radioRow->setRowEnabled(state.available);
        turn(*radio, state.powered);
        radioRow->setHint(!state.available     ? "블루투스 장치를 찾을 수 없어요"
                          : !state.powered     ? "꺼짐"
                          : connected.empty() ? "켜짐 · 연결된 기기 없음"
                                              : "연결됨 · " + connected);
    });
    bindMessage(page, *bluetooth, [&model] { return model.bluetoothStatus; });
    bindMessage(page, *bluetooth, [&model]() -> std::string {
        const auto &state = model.system.bluetooth();
        if (!state.available) return "";
        if (!state.powered) return "블루투스를 켜면 등록된 기기가 보여요";
        return state.devices.empty() ? "등록된 기기가 없어요" : "";
    });
    page.bind([&model, bluetooth = bluetooth.get(), fixed = bluetooth->rows().size(), shown = std::vector<BluetoothDevice>(),
               busy = std::set<std::string>()]() mutable {
        const auto &state = model.system.bluetooth();
        const auto devices = state.powered ? state.devices : std::vector<BluetoothDevice>();
        if (shown == devices && busy == model.bluetoothBusy) return;
        shown = devices;
        busy = model.bluetoothBusy;
        std::vector<std::shared_ptr<Row>> rows;
        for (const auto &device : shown) {
            const bool waits = busy.contains(device.address);
            auto row = SettingRow::create(
                device.name.empty() ? device.address : device.name,
                (waits              ? device.connected ? "연결 해제 중…" : "연결 중…"
                 : device.connected ? "연결됨"
                                    : "연결 안 됨") +
                    std::string(device.battery >= 0 ? " · 배터리 " + std::to_string(device.battery) + "%" : "")
            );
            row->setIcon(device.icon.find("head") != std::string::npos || device.icon.starts_with("audio") ? "headphones"
                         : device.icon == "input-mouse"                                                    ? "computermouse"
                         : device.icon == "input-keyboard"                                                 ? "keyboard"
                                                                                                           : "bluetooth",
                         theme::inkMuted());
            row->addButton(PillButton::create(device.connected ? "연결 해제" : "연결", [&model, device] {
                   model.toggleBluetoothDevice(device);
               }, device.connected ? PillButton::Style::Plain : PillButton::Style::Prominent))
                ->setEnabled(!waits);
            rows.push_back(row);
        }
        bluetooth->replaceRows(fixed, std::move(rows));
    });
}

// ---- 소리 ----

void buildSound(Page &page, Model &model) {
    auto output = page.addCard("출력");
    auto volume = output->add(SliderRow::create("출력 음량", "speaker.fill", "speaker.wave.3.fill", 0, 1));
    volume->onChange = [&model](float value) { model.system.setVolume(value); };
    auto muteRow = output->add(SettingRow::create("음소거"));
    auto mute = muteRow->addSwitch([&model](bool on) {
        if (on != model.system.audio().muted) model.system.toggleMute();
    });
    page.bind([&model, volume, muteRow, mute] {
        const auto &audio = model.system.audio();
        volume->setRowEnabled(audio.available);
        volume->setValue(float(std::min(audio.volume, 1.0)));
        muteRow->setRowEnabled(audio.available);
        muteRow->setHint(!audio.available ? "출력 장치를 찾을 수 없어요" : audio.muted ? "음소거됨" : "소리 켜짐");
        turn(*mute, audio.muted);
    });
    auto input = page.addCard("마이크 입력");
    auto microphoneRow = input->add(SettingRow::create("마이크 음소거"));
    auto microphone = microphoneRow->addSwitch([&model](bool on) {
        if (on != model.system.audio().microphoneMuted) model.system.toggleMicrophoneMute();
    });
    page.bind([&model, microphoneRow, microphone] {
        const auto &audio = model.system.audio();
        microphoneRow->setRowEnabled(audio.microphoneAvailable);
        microphoneRow->setIcon(audio.microphoneMuted ? "mic.slash.fill" : "mic.fill", theme::inkMuted());
        microphoneRow->setHint(!audio.microphoneAvailable ? "마이크를 찾을 수 없어요"
                               : (audio.microphoneMuted ? "음소거됨" : "마이크 켜짐") + std::string(" · 입력 음량 ") +
                                     percent(audio.microphoneVolume));
        turn(*microphone, audio.microphoneMuted);
    });
}

// ---- 입력 · 한글 · 트랙패드 ----

// A slider that writes the file. It does so once it has come to rest, not for every step.
void addSpeed(Page &page, Card &card, Model &model, const char *title, float low, float high, InputKey key,
              std::optional<double> InputsConfig::*field) {
    auto row = card.add(SliderRow::create(title, nullptr, nullptr, low, high));
    row->format = [](float value) {
        char text[16];
        std::snprintf(text, sizeof(text), "%.2f×", double(value));
        return std::string(text);
    };
    struct Draft {
        int changes = 0; // the newest one writes
    };
    auto draft = std::make_shared<Draft>();
    std::weak_ptr<Slider> weak = row->slider();
    // Calls itself while the mouse is still down
    auto settle = std::make_shared<std::function<void(int)>>();
    *settle = [&model, draft, weak, key, again = std::weak_ptr(settle)](int change) {
        model.after(350, [&model, draft, weak, key, change, again] {
            const auto slider = weak.lock();
            const auto next = again.lock();
            if (!slider || !next || change != draft->changes) return;
            if (slider->isTracking()) return (*next)(change);
            draft->changes = 0;
            char text[16];
            std::snprintf(text, sizeof(text), "%.2f", std::round(double(slider->value()) * 20) / 20);
            model.setInput(key, text);
        });
    };
    row->onChange = [draft, settle](float) { (*settle)(++draft->changes); };
    page.bind([&model, row, draft, field] {
        const auto value = model.inputs ? (*model.inputs).*field : std::nullopt;
        row->setRowEnabled(value.has_value());
        if (draft->changes == 0) row->setValue(float(value.value_or(1)));
    });
}

void buildInput(Page &page, Model &model) {
    auto ime = page.addCard("한글 입력기");
    auto stateRow = ime->add(SettingRow::create("hanul-ime"));
    auto badge = Badge::create();
    stateRow->setTrailing(badge, [raw = badge.get()] { return raw->fittedSize(); });
    auto startRow = ime->add(SettingRow::create("자동 시작", "로그인하면 한글 입력기를 자동으로 켜요"));
    auto start = startRow->addSwitch([&model](bool on) { model.setImeEnabled(on); });
    auto toggle = PillButton::create("한/영 전환", [&model] { model.system.toggleIme(); });
    auto restart = PillButton::create("다시 시작", [&model] { model.restartIme(); }, PillButton::Style::Plain, "arrow.clockwise");
    ime->add(ButtonsRow::create({toggle, restart}));
    page.bind([&model, stateRow, badge, startRow, start, toggle, restart] {
        const bool active = model.imeActive || model.system.ime().running;
        const bool known = model.imeKnown || active;
        badge->set(!known ? "확인하는 중…" : active ? "실행 중" : "꺼짐",
                   !known ? Badge::Tone::Neutral : active ? Badge::Tone::Good : Badge::Tone::Bad);
        stateRow->setHint(!active ? "입력기가 꺼져 있으면 다시 시작을 눌러 주세요"
                          : model.system.ime().mode == "hangul" ? "현재 모드: 한글"
                                                                : "현재 모드: 영문");
        startRow->setRowEnabled(model.imeKnown);
        turn(*start, model.imeEnabled);
        toggle->setEnabled(model.system.ime().running);
        restart->setText(model.imeRestarting ? "다시 시작하는 중…" : "다시 시작");
        restart->setEnabled(!model.imeRestarting);
    });
    bindMessage(page, *ime, [&model] { return model.imeStatus; });

    auto pad = page.addCard("트랙패드");
    auto dragRow = pad->add(SettingRow::create("3손가락 드래그", "세 손가락으로 창을 옮기거나 글자를 선택해요"));
    auto drag = dragRow->addSwitch([&model](bool on) { model.setInput(InputKey::Drag3fg, on ? "1" : "0"); });
    auto tapRow = pad->add(SettingRow::create("탭 앤 드래그", "두 번째 탭을 누른 채 끌어요. 켜면 탭 반응이 약 0.18초 느려져요"));
    auto tap = tapRow->addSwitch([&model](bool on) { model.setInput(InputKey::TapAndDrag, on ? "true" : "false"); });
    addSpeed(page, *pad, model, "포인터 속도", 0.9f, 1.6f, InputKey::PointerSpeed, &InputsConfig::pointerSpeed);
    addSpeed(page, *pad, model, "스크롤 속도", 0.6f, 1.5f, InputKey::ScrollSpeed, &InputsConfig::scrollSpeed);

    auto keys = page.addCard("키보드 반복", "키를 길게 누를 때의 반응이에요");
    static constexpr std::array<int, 4> delays{200, 250, 350, 500};
    static constexpr std::array<int, 3> rates{25, 31, 40};
    auto delayRow = keys->add(SettingRow::create("반복 시작까지"));
    auto delay = delayRow->addSegments({"200ms", "250ms", "350ms", "500ms"}, 288, [&model](size_t i) {
        model.setInput(InputKey::RepeatDelay, std::to_string(delays[i]));
    });
    auto rateRow = keys->add(SettingRow::create("반복 속도"));
    auto rate = rateRow->addSegments({"초당 25회", "초당 31회", "초당 40회"}, 288, [&model](size_t i) {
        model.setInput(InputKey::RepeatRate, std::to_string(rates[i]));
    });
    page.bind([&model, dragRow, drag, tapRow, tap, delayRow, delay, rateRow, rate] {
        const auto inputs = model.inputs.value_or(InputsConfig{});
        dragRow->setRowEnabled(inputs.drag3fg.has_value());
        turn(*drag, inputs.drag3fg.value_or(false));
        tapRow->setRowEnabled(inputs.tapAndDrag.has_value());
        turn(*tap, inputs.tapAndDrag.value_or(false));
        // A value of the user's own is not among the choices: then none is selected, and the row says it
        const auto show = [](SettingRow &row, SegmentedControl &control, const auto &choices, std::optional<int> value,
                             const std::string &before, const std::string &after) {
            const auto index = value ? indexOf(choices, *value) : std::nullopt;
            row.setRowEnabled(value.has_value());
            row.setHint(value && !index ? "지금 " + before + std::to_string(*value) + after : "");
            select(control, index);
        };
        show(*delayRow, *delay, delays, inputs.repeatDelay, "", "ms");
        show(*rateRow, *rate, rates, inputs.repeatRate, "초당 ", "회");
    });
    auto status = page.addCard("");
    bindMessage(page, *status, [&model] { return model.inputsStatus; });
}

// ---- 창 · 멀티태스킹 ----

void addGuide(Page &page, const char *title, const char *note, std::vector<std::pair<const char *, const char *>> items) {
    auto card = page.addCard(title, note);
    for (const auto &[what, how] : items) card->add(SettingRow::create(what))->addValue()->setText(how);
}

void buildWindows(Page &page, Model &model) {
    auto layoutCard = page.addCard("창 배치");
    static const std::array<std::string, 3> layouts{"scrolling", "dwindle", "monocle"};
    static constexpr std::array<const char *, 3> notes{
        "Open Canvas: 창이 옆으로 이어지는 넓은 캔버스예요",
        "타일 분할: 화면을 나눠 모든 창을 한 번에 보여 줘요",
        "집중: 창 하나를 화면 가득 채워요",
    };
    auto layoutRow = layoutCard->add(SettingRow::create("기본 레이아웃"));
    auto layout = layoutRow->addSegments({"Open Canvas", "타일 분할", "집중"}, 300, [&model](size_t i) {
        model.setLayout(layouts[i]);
    });
    page.bind([&model, layoutRow, layout, note = page.note()] {
        const auto index = model.hyprland.ready() ? indexOf(layouts, model.hyprland.layout()) : std::nullopt;
        layoutRow->setRowEnabled(model.hyprland.ready());
        select(*layout, index);
        note->setText(index ? notes[*index] : "");
    });

    auto handling = page.addCard("창 직접 조작", "창 배치와 이 두 설정은 다시 로그인하면 Hyprland 설정 파일의 값으로 돌아가요");
    auto snapRow = handling->add(SettingRow::create("Aero Snap", "떠 있는 창을 옮길 때 다른 창과 화면 끝에 달라붙어요"));
    auto snap = snapRow->addSwitch([&model](bool on) { model.setSnap(on); });
    auto resizeRow = handling->add(SettingRow::create("테두리 드래그 리사이즈", "창 테두리를 끌어서 크기를 바꿔요"));
    auto resize = resizeRow->addSwitch([&model](bool on) { model.setResizeOnBorder(on); });
    page.bind([&model, snapRow, snap, resizeRow, resize] {
        snapRow->setRowEnabled(model.snap.has_value());
        turn(*snap, model.snap.value_or(false));
        resizeRow->setRowEnabled(model.resizeOnBorder.has_value());
        turn(*resize, model.resizeOnBorder.value_or(false));
    });
    bindMessage(page, *handling, [&model] { return model.windowsStatus; });

    addGuide(page, "Windows 11 단축키", "",
             {{"시작 메뉴", "Win"},
              {"통합 검색", "Win + Space"},
              {"빠른 설정", "Win + A"},
              {"설정", "Win + I"},
              {"바탕화면 보기 · 되돌리기", "Win + D"},
              {"왼쪽 · 오른쪽 절반", "Win + ← / →"},
              {"최대화 · 원래 자리로", "Win + ↑ / ↓"},
              {"화면 캡처", "Win + Shift + S"},
              {"화면 잠금", "Win + L"}});
    addGuide(page, "트랙패드 제스처", "",
             {{"창 이동 · 글자 선택", "3손가락 드래그"},
              {"공간 전환", "4손가락 좌우"},
              {"미션 컨트롤 (모든 창)", "4손가락 위"},
              {"익스포제 (현재 공간의 창)", "4손가락 아래"},
              {"시작 메뉴", "4손가락 오므리기"}});
}

// ---- 에이전트 ----

void buildAgent(Page &page, Model &model) {
    const auto addBadge = [](Card &card, const char *title) {
        auto row = card.add(SettingRow::create(title));
        auto badge = Badge::create();
        row->setTrailing(badge, [raw = badge.get()] { return raw->fittedSize(); });
        return badge;
    };
    auto state = page.addCard("상태");
    auto daemon = addBadge(*state, "에이전트 데몬 (os-agentd)");
    auto bridge = addBadge(*state, "화면 제어 도구 (os-bridge MCP)");
    auto accessibility = addBadge(*state, "앱 접근성 (AT-SPI)");
    page.bind([&model, daemon, bridge, accessibility] {
        const int running = model.agent.runningCount();
        daemon->set(!model.agent.online() ? "오프라인" : running > 0 ? "연결됨 · " + std::to_string(running) + "개 실행 중" : "연결됨",
                    model.agent.online() ? Badge::Tone::Good : Badge::Tone::Bad);
        bridge->set(model.bridgeTools < 0    ? "확인하는 중…"
                    : model.bridgeTools == 0 ? "응답 없음"
                                             : std::to_string(model.bridgeTools) + "개 툴",
                    model.bridgeTools < 0    ? Badge::Tone::Neutral
                    : model.bridgeTools == 0 ? Badge::Tone::Bad
                                             : Badge::Tone::Good);
        accessibility->set(model.accessibility.empty() ? "확인하는 중…" : model.accessibility,
                           model.accessibility.empty() ? Badge::Tone::Neutral
                           : model.accessibilityWorks  ? Badge::Tone::Good
                                                       : Badge::Tone::Bad);
    });

    auto engines = page.addCard("에이전트 엔진", " ");
    static const std::array<std::string, 3> names{"claude", "codex", "agy"};
    auto engineRow = engines->add(SettingRow::create("기본 엔진"));
    auto engine = engineRow->addSegments({"Claude", "Codex", "Agy"}, 264, [&model](size_t i) {
        model.agent.setDefaultEngine(names[i]);
        // It stays with the old one when it refuses, and then says nothing about it
        model.after(1000, [&model] { model.refreshSoon(); });
    });
    page.bind([&model, engineRow, engine, note = page.note()] {
        const auto &status = model.agent.status();
        engineRow->setRowEnabled(model.agent.online());
        std::string missing;
        for (size_t i = 0; i < names.size(); ++i) {
            const bool installed = std::ranges::find(status.availableEngines, names[i]) != status.availableEngines.end();
            const bool enabled = installed || status.availableEngines.empty();
            if (engine->segments()[i].enabled != enabled) engine->setSegmentEnabled(enabled, i);
            if (!enabled) missing += (missing.empty() ? "" : ", ") + names[i];
        }
        select(*engine, model.agent.online() ? indexOf(names, status.defaultEngine) : std::nullopt);
        note->setText(!missing.empty() ? "설치되지 않아서 고를 수 없는 엔진: " + missing : "빠른 에이전트와 통합 검색의 질문을 처리해요");
    });

    auto log = page.addCard("권한 · 감사 로그");
    auto modeRow = log->add(SettingRow::create("권한 모드"));
    modeRow->addButton(PillButton::create("새로고침", [&model] { model.loadAudit(); }, PillButton::Style::Plain, "arrow.clockwise"));
    page.bind([&model, modeRow] {
        static const std::map<std::string, std::string> modes{
            {"full", "전체 허용"}, {"auto", "자동 안전 확인"}, {"plan", "읽기 전용"}
        };
        const auto mode = model.agent.config()["permissionMode"].string();
        const auto known = modes.find(mode);
        modeRow->setTitle(mode.empty() ? "최근 활동" : "권한 모드: " + (known == modes.end() ? mode : known->second));
        modeRow->setHint(mode == "full" ? "에이전트가 묻지 않고 모든 명령을 실행해요" : "");
    });
    bindMessage(page, *log, [&model]() -> std::string {
        if (!model.auditStatus.empty()) return model.auditStatus;
        if (!model.audit.empty()) return "";
        return model.auditLoading ? "불러오는 중…" : "아직 기록된 동작이 없어요";
    });
    page.bind([&model, log = log.get(), fixed = log->rows().size(), shown = std::vector<Model::AuditEntry>()]() mutable {
        if (shown == model.audit) return;
        shown = model.audit;
        std::vector<std::shared_ptr<Row>> rows;
        for (const auto &entry : shown) rows.push_back(LogRow::create(entry.time, entry.action, entry.detail, entry.ok));
        log->replaceRows(fixed, std::move(rows));
    });
}

// ---- 전원 · 시스템 ----

std::string duration(int minutes) {
    const int hours = minutes / 60;
    return (hours > 0 ? std::to_string(hours) + "시간 " : "") + std::to_string(minutes % 60) + "분";
}

// Asks once more before it ends the session. The question goes away by itself.
std::shared_ptr<PillButton>
makeGuardedButton(Model &model, const char *title, const char *question, const char *symbolName, std::function<void()> action) {
    auto asked = std::make_shared<int>(0);
    auto self = std::make_shared<std::weak_ptr<PillButton>>();
    auto button = PillButton::create(title, [&model, title, question, asked, self, action = std::move(action)] {
        const auto button = self->lock();
        if (!button) return;
        if (*asked > 0) {
            *asked = 0;
            button->setText(title);
            button->setStyle(PillButton::Style::Plain);
            model.refreshSoon();
            action();
            return;
        }
        static int count = 0;
        const int turn = *asked = ++count;
        button->setText(question);
        button->setStyle(PillButton::Style::Destructive);
        model.refreshSoon();
        model.after(4000, [&model, title, asked, self, turn] {
            const auto button = self->lock();
            if (!button || *asked != turn) return;
            *asked = 0;
            button->setText(title);
            button->setStyle(PillButton::Style::Plain);
            model.refreshSoon();
        });
    }, PillButton::Style::Plain, symbolName);
    *self = button;
    return button;
}

void buildPower(Page &page, Model &model) {
    auto profileCard = page.addCard("전원 프로필");
    static const std::array<std::string, 3> profiles{"power-saver", "balanced", "performance"};
    auto profileRow = profileCard->add(SettingRow::create("전원 프로필"));
    auto profile = profileRow->addSegments({"절전", "균형", "고성능"}, 264, [&model](size_t i) {
        model.system.setPowerProfile(profiles[i]);
    });
    page.bind([&model, profileRow, profile] {
        const auto &state = model.system.powerProfile();
        profileRow->setRowEnabled(!state.active.empty());
        profileRow->setHint(state.active.empty() ? "power-profiles-daemon이 응답하지 않아요" : "");
        for (size_t i = 0; i < profiles.size(); ++i) {
            const bool offered = state.active.empty() || std::ranges::find(state.available, profiles[i]) != state.available.end();
            if (profile->segments()[i].enabled != offered) profile->setSegmentEnabled(offered, i);
        }
        select(*profile, indexOf(profiles, state.active));
    });

    auto battery = page.addCard("배터리");
    auto levelRow = battery->add(SettingRow::create("잔량"));
    auto level = levelRow->addValue();
    auto powerRow = battery->add(SettingRow::create("전력"));
    auto power = powerRow->addValue();
    auto cyclesRow = battery->add(SettingRow::create("충전 사이클"));
    auto cycles = cyclesRow->addValue();
    auto healthRow = battery->add(SettingRow::create("성능 상태"));
    auto health = healthRow->addValue();
    page.bind([&model, battery = battery.get(), levelRow, level, powerRow, power, cyclesRow, cycles, healthRow, health] {
        const auto &b = model.battery();
        const bool charging = b.status == BatteryState::Status::Charging;
        levelRow->setIcon(charging            ? "battery.100.bolt"
                          : b.percent > 85 ? "battery.100"
                          : b.percent > 60 ? "battery.75"
                          : b.percent > 35 ? "battery.50"
                          : b.percent > 10 ? "battery.25"
                                           : "battery.0",
                          charging ? theme::green() : b.available && b.percent <= 10 ? theme::red() : theme::ink());
        level->setText(!b.available ? "배터리 없음"
                                    : std::to_string(b.percent) + "% · " +
                                          (charging                                       ? "충전 중"
                                           : b.status == BatteryState::Status::Full ? "충전 완료"
                                           : b.onAcPower                                ? "전원 연결됨"
                                                                                        : "배터리 사용 중"));
        std::string rate;
        if (b.watts) {
            char text[32];
            std::snprintf(text, sizeof(text), "%.1f W", *b.watts);
            rate = text;
            if (const auto minutes = b.minutesLeft()) rate += (charging ? " · 완충까지 " : " · 남은 시간 ") + duration(*minutes);
        }
        power->setText(rate.empty() ? "확인할 수 없음" : rate);
        cycles->setText(std::to_string(b.cycleCount) + "회");
        const bool knowsHealth = b.energyFullWh > 0 && b.energyDesignWh > 0;
        if (knowsHealth) {
            char text[48];
            std::snprintf(text, sizeof(text), "%.0f%% · %.1f / %.1f Wh", std::min(100.0, 100 * b.energyFullWh / b.energyDesignWh),
                          b.energyFullWh, b.energyDesignWh);
            health->setText(text);
        }
        battery->setRowHidden(powerRow, !b.available);
        battery->setRowHidden(cyclesRow, !b.available || b.cycleCount == 0);
        battery->setRowHidden(healthRow, !knowsHealth);
    });

    auto session = page.addCard("세션");
    session->add(ButtonsRow::create({
        PillButton::create("잠금", [&model] { model.system.lockScreen(); }, PillButton::Style::Plain, "lock.fill"),
        PillButton::create("절전", [&model] { model.system.suspend(); }, PillButton::Style::Plain, "moon.fill"),
        makeGuardedButton(model, "로그아웃", "한 번 더 눌러 로그아웃", "rectangle.portrait.and.arrow.right",
                          [&model] { model.system.logOut(); }),
        makeGuardedButton(model, "다시 시작", "한 번 더 눌러 다시 시작", "arrow.counterclockwise", [&model] { model.system.reboot(); }),
        makeGuardedButton(model, "종료", "한 번 더 눌러 종료", "power", [&model] { model.system.powerOff(); }),
    }));

    auto machine = page.addCard("시스템 정보");
    page.bind([&model, machine = machine.get(), shown = std::vector<std::pair<std::string, std::string>>()]() mutable {
        if (shown == model.machine) return;
        shown = model.machine;
        std::vector<std::shared_ptr<Row>> rows;
        for (const auto &[label, value] : shown) {
            auto row = SettingRow::create(label);
            row->addValue()->setText(value.empty() ? "확인할 수 없음" : value);
            rows.push_back(row);
        }
        machine->replaceRows(0, std::move(rows));
    });
}
} // namespace

std::shared_ptr<Page> makePage(Section section, Model &model) {
    auto page = Page::create();
    switch (section) {
        case Section::Appearance: buildAppearance(*page, model); break;
        case Section::Network: buildNetwork(*page, model); break;
        case Section::Sound: buildSound(*page, model); break;
        case Section::Input: buildInput(*page, model); break;
        case Section::Windows: buildWindows(*page, model); break;
        case Section::Agent: buildAgent(*page, model); break;
        case Section::Power: buildPower(*page, model); break;
    }
    addFailure(*page, model);
    return page;
}
