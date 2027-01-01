// Runs on a private bus (dbus-run-session with bus.conf), never on the desktop's.
#include "check.hpp"

#include "os_services/os_services.hpp"
#include "os_services/paths.hpp"

using namespace os_services;
using check::TempDir;

namespace {

// Other programs on the bus
struct Apps final : Service {
    Reactor reactor;
    ProcessRunner runner{reactor};
    const char* name() const override { return "apps"; }
    int fd() const override { return reactor.fd(); }
    void dispatch() override { reactor.dispatch(); }

    int start(std::vector<std::string> args) {
        std::vector<std::string> argv{"python3", OS_SERVICES_TEST_DIR "/fake_apps.py"};
        argv.insert(argv.end(), args.begin(), args.end());
        return runner.run(argv, [](const ProcessResult& r) { if (!r.err.empty()) std::cerr << r.err; });
    }
};

struct Fixture {
    EventLoop loop;
    Apps apps;
    TempDir tmp;
    std::string log;
    Fixture() : log(tmp.write("log", "")) { loop.add(apps); }

    ProcessResult run(std::vector<std::string> argv) {
        ProcessResult result;
        bool done = false;
        apps.runner.run(std::move(argv), [&](const ProcessResult& r) { result = r; done = true; });
        CHECK(loop.runUntil([&] { return done; }, 5000));
        return result;
    }
    bool logs(const std::string& line, int timeout = 3000) {
        // The log is a file of another process, so look at it every few milliseconds
        for (int i = 0; i < timeout / 20; i++) {
            if (("\n" + tmp.read("log")).find("\n" + line + "\n") != std::string::npos) return true;
            loop.runFor(20);
        }
        return false;
    }
    void idle() {
        loop.runFor(400);
        loop.resetCounters();
        loop.runFor(2000);
        CHECK_EQ(loop.wakeups(), 0u);
    }
};

const std::vector<std::string> kNotify{"busctl", "--user", "call", "org.freedesktop.Notifications",
                                       "/org/freedesktop/Notifications", "org.freedesktop.Notifications"};

std::vector<std::string> notify(std::vector<std::string> rest) {
    std::vector<std::string> argv = kNotify;
    argv.insert(argv.begin() + 3, "--"); // negative numbers are not options
    argv.insert(argv.end(), rest.begin(), rest.end());
    return argv;
}

} // namespace

TEST(notifications_notify_send) {
    Fixture f;
    NotificationService n(BusRole::ActiveShell);
    f.loop.add(n);
    CHECK(n.start());
    CHECK(f.loop.runUntil([&] { return n.isServer(); }, 2000));
    CHECK_EQ(f.run(notify({"GetServerInformation"})).out, "ssss \"os-shell\" \"libos-services\" \"1.0\" \"1.2\"\n");
    CHECK(f.run(notify({"GetCapabilities"})).out.find("\"actions\"") != std::string::npos);

    int received = 0;
    n.received.connect([&](const Notification&) { received++; });
    const auto sent = f.run({"notify-send", "-p", "-a", "테스트", "-u", "critical", "-i", "firefox", "-h", "int:value:40",
                             "-c", "im.received", "제목", "<b>본문</b> &amp; 끝"});
    CHECK_EQ(sent.exitCode, 0);
    CHECK_EQ(received, 1);
    REQUIRE(n.toasts().size() == 1);
    const Notification& t = n.toasts()[0];
    CHECK_EQ(trim(sent.out), std::to_string(t.id));
    CHECK_EQ(t.appName, "테스트");
    CHECK_EQ(t.summary, "제목");
    CHECK_EQ(t.body, "본문 & 끝");
    CHECK_EQ(t.appIcon + t.imagePath, "firefox"); // libnotify 0.8 sends -i as image-path
    CHECK_EQ(t.category, "im.received");
    CHECK_EQ(t.progress, 40);
    CHECK(t.urgency == Notification::Urgency::Critical);
    CHECK_EQ(t.expiresMs, 0); // critical ones wait for the user

    // The same id updates in place
    f.run({"notify-send", "-r", std::string(trim(sent.out)), "-t", "300", "새 제목"});
    CHECK_EQ(n.toasts().size(), 1u);
    CHECK_EQ(n.toasts()[0].summary, "새 제목");
    CHECK_EQ(n.history().size(), 1u);
    CHECK(f.loop.runUntil([&] { return n.toasts().empty(); }, 1500)); // expired
    CHECK_EQ(n.history().size(), 1u);
    f.idle();
}

TEST(notifications_actions_and_closing) {
    Fixture f;
    NotificationService n(BusRole::ActiveShell);
    f.loop.add(n);
    n.start();
    CHECK(f.loop.runUntil([&] { return n.isServer(); }, 2000));

    // notify-send stays until the user picks an action, and prints it
    std::string picked;
    bool ended = false;
    const auto ask = [&] {
        ended = false;
        f.apps.runner.run({"notify-send", "-A", "yes=예", "-A", "no=아니요", "질문"}, [&](const ProcessResult& r) {
            picked = trim(r.out);
            ended = true;
        });
        CHECK(f.loop.runUntil([&] { return !n.toasts().empty(); }, 3000));
    };
    ask();
    REQUIRE(!n.toasts().empty() && n.toasts()[0].actions.size() == 2);
    CHECK_EQ(n.toasts()[0].actions[1].label, "아니요");
    n.invokeAction(n.toasts()[0].id, "yes", "token-1");
    CHECK(f.loop.runUntil([&] { return ended; }, 3000));
    CHECK_EQ(picked, "yes");
    CHECK(n.toasts().empty());

    ask();
    n.remove(n.toasts()[0].id); // the app hears about it and gives up
    CHECK(f.loop.runUntil([&] { return ended; }, 3000));
    CHECK_EQ(picked, "");

    // The app takes it back
    const auto sent = f.run({"notify-send", "-p", "취소될 알림"});
    f.run(notify({"CloseNotification", "u", std::string(trim(sent.out))}));
    CHECK(f.loop.runUntil([&] { return n.toasts().empty(); }, 1000));

    // A toast under the pointer stays
    f.run({"notify-send", "-t", "250", "읽는 중"});
    n.setHovered(true);
    f.loop.runFor(600);
    CHECK_EQ(n.toasts().size(), 1u);
    n.setHovered(false);
    CHECK(f.loop.runUntil([&] { return n.toasts().empty(); }, 1500));

    // Do not disturb: no toast, but still in the history
    n.clear();
    CHECK(n.history().empty());
    n.setDnd(true);
    f.run({"notify-send", "조용히"});
    f.run({"notify-send", "-e", "일회성"}); // transient ones leave no trace
    CHECK(n.toasts().empty());
    CHECK_EQ(n.history().size(), 1u);
    n.setDnd(false);

    for (int i = 0; i < 25; i++) f.run({"notify-send", "n" + std::to_string(i)});
    CHECK_EQ(n.toasts().size(), NotificationService::kToastsMax);
    CHECK_EQ(n.history().size(), NotificationService::kHistoryMax);
    CHECK_EQ(n.toasts()[0].summary, "n24");
}

TEST(notifications_images_and_bad_input) {
    Fixture f;
    NotificationService n(BusRole::ActiveShell);
    f.loop.add(n);
    n.start();
    CHECK(f.loop.runUntil([&] { return n.isServer(); }, 2000));
    // 2x1 RGB with a padded row: orange, blue
    f.run(notify({"Notify", "susssasa{sv}i", "app", "0", "", "그림", "", "0", "1", "image-data", "(iiibiiay)", "2", "1", "8",
                  "false", "8", "3", "8", "255", "128", "0", "0", "0", "255", "9", "9", "5000"}));
    REQUIRE(n.toasts().size() == 1);
    REQUIRE(n.toasts()[0].image);
    CHECK_EQ(n.toasts()[0].image->width, 2);
    CHECK(n.toasts()[0].image->pixels == (std::vector<uint8_t>{255, 128, 0, 255, 0, 0, 255, 255}));
    IconResolver icons;
    CHECK(NotificationService::icon(n.toasts()[0], 64, icons) != nullptr);

    // Sizes that do not fit the data must not be believed
    for (const char* width : {"4000", "-2", "2147483647"})
        f.run(notify({"Notify", "susssasa{sv}i", "app", "0", "", "거짓", "", "0", "1", "image-data", "(iiibiiay)", width, "1", "8",
                      "false", "8", "3", "3", "1", "2", "3", "5000"}));
    CHECK_EQ(n.toasts().size(), 4u);
    CHECK(!n.toasts()[0].image && !n.toasts()[1].image && !n.toasts()[2].image);
    // A photograph is kept no larger than anything draws it
    std::vector<std::string> photo{"Notify", "susssasa{sv}i", "app", "0", "", "사진", "", "0", "1", "image-data", "(iiibiiay)",
                                   "2048", "2", "6144", "false", "8", "3", "12288"};
    for (int i = 0; i < 4096; i++) photo.insert(photo.end(), {"200", "100", "50"});
    photo.push_back("5000");
    f.run(notify(photo));
    REQUIRE(n.toasts()[0].summary == "사진" && n.toasts()[0].image);
    CHECK_EQ(n.toasts()[0].image->width, 512);
    CHECK_EQ(n.toasts()[0].image->height, 1);
    CHECK_EQ(n.toasts()[0].image->pixels.size(), 512u * 4);
    CHECK(std::equal(n.toasts()[0].image->pixels.end() - 4, n.toasts()[0].image->pixels.end(),
                     std::vector<uint8_t>{200, 100, 50, 255}.begin()));
    // An odd number of action strings
    f.run(notify({"Notify", "susssasa{sv}i", "app", "0", "", "홀수", "", "3", "default", "열기", "lonely", "0", "-1"}));
    CHECK(n.toasts()[0].hasDefaultAction);
    CHECK_EQ(n.toasts()[0].actions.size(), 1u); // only the pair
}

TEST(notifications_take_over_from_running_daemon) {
    Fixture f;
    const int other = f.apps.start({"owner", "org.freedesktop.Notifications", f.log});
    CHECK(f.loop.runUntil([&] { return false; }, 700) == false);
    NotificationService waiting(BusRole::ActiveShell), reader(BusRole::ReadOnly);
    f.loop.add(waiting);
    f.loop.add(reader);
    CHECK(waiting.start());
    CHECK(reader.start());
    f.loop.runFor(300);
    CHECK(!waiting.isServer()); // nothing stolen
    f.idle();
    f.apps.runner.kill(other);
    CHECK(f.loop.runUntil([&] { return waiting.isServer(); }, 2000));
    CHECK(!reader.isServer());
    f.run({"notify-send", "인계"});
    CHECK_EQ(waiting.toasts().size(), 1u);
}

TEST(tray_item_and_menu) {
    Fixture f;
    SniTrayService tray(BusRole::ActiveShell);
    f.loop.add(tray);
    CHECK(tray.start());
    CHECK(f.loop.runUntil([&] { return tray.isWatcher(); }, 2000));
    const int app = f.apps.start({"tray", "fake", f.log});
    CHECK(f.loop.runUntil([&] { return !tray.items().empty(); }, 4000));
    REQUIRE(tray.items().size() == 1);
    const TrayItem& item = *tray.items()[0];
    const std::string key = item.key;
    CHECK_EQ(item.title, "가짜 트레이");
    CHECK_EQ(item.status, "Active");
    CHECK_EQ(item.menuPath, "/Menu");
    CHECK_EQ(item.tooltipTitle, "도구");
    REQUIRE(item.iconPixmaps.size() == 1);
    CHECK(item.iconPixmaps[0]->pixels == (std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 0, 0, 0, 0}));
    IconResolver icons;
    const ImagePtr icon = tray.icon(key, 32, icons);
    CHECK(icon && icon->width == 32);
    const auto listed = f.run({"busctl", "--user", "get-property", "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                               "org.kde.StatusNotifierWatcher", "RegisteredStatusNotifierItems"});
    CHECK(listed.out.starts_with("as 1 ") && listed.out.find("/StatusNotifierItem") != std::string::npos);

    MenuItem menu;
    const auto read = [&](int parent) {
        bool ok = false, done = false;
        tray.fetchMenu(key, [&](bool success, const MenuItem& root) { ok = success; menu = root; done = true; }, parent);
        CHECK(f.loop.runUntil([&] { return done; }, 3000));
        return ok;
    };
    CHECK(read(0));
    REQUIRE(menu.children.size() == 6);
    CHECK_EQ(menu.children[0].label, "열기 A_B");
    CHECK(menu.children[1].separator);
    CHECK(menu.children[2].toggle == MenuItem::Toggle::Check && menu.children[2].checked);
    CHECK(menu.children[3].submenu && menu.children[3].children.size() == 1);
    CHECK(menu.children[3].children[0].toggle == MenuItem::Toggle::Radio);
    CHECK(!menu.children[4].enabled);
    CHECK(!menu.children[5].visible);
    CHECK(f.logs("AboutToShow 0"));

    bool menuChanged = false;
    tray.menuChanged.connect([&](const std::string& k) { menuChanged = k == key; });
    tray.clickMenuItem(key, 3);
    CHECK(f.loop.runUntil([&] { return menuChanged; }, 3000));
    CHECK(read(0));
    CHECK(!menu.children[2].checked);
    tray.activate(key, 10, 20);
    CHECK(f.logs("Activate 10 20"));
    tray.secondaryActivate(key, 1, 2);
    CHECK(f.logs("SecondaryActivate 1 2"));
    tray.scroll(key, 120);
    CHECK(f.logs("Scroll 120 vertical"));
    tray.clickMenuItem(key, 1);
    CHECK(f.loop.runUntil([&] { return tray.item(key)->status == "NeedsAttention" && tray.item(key)->title == "바뀐 제목"; }, 3000));

    f.idle();
    f.apps.runner.kill(app);
    CHECK(f.loop.runUntil([&] { return tray.items().empty(); }, 2000));
    bool answered = false;
    tray.fetchMenu(key, [&](bool ok, const MenuItem&) { answered = !ok; });
    CHECK(f.loop.runUntil([&] { return answered; }, 1000));
}

TEST(tray_beside_a_running_watcher) {
    Fixture f;
    auto quickshell = std::make_unique<SniTrayService>(BusRole::ActiveShell); // stands for the running shell
    SniTrayService reader(BusRole::ReadOnly), next(BusRole::ActiveShell);
    f.loop.add(*quickshell);
    f.loop.add(reader);
    f.loop.add(next);
    quickshell->start();
    CHECK(f.loop.runUntil([&] { return quickshell->isWatcher(); }, 2000));
    f.apps.start({"tray", "fake", f.log});
    CHECK(f.loop.runUntil([&] { return !quickshell->items().empty(); }, 4000));
    reader.start();
    next.start();
    CHECK(f.loop.runUntil([&] { return !reader.items().empty() && !next.items().empty(); }, 2000));
    CHECK(!reader.isWatcher() && !next.isWatcher() && quickshell->isWatcher());
    CHECK_EQ(reader.items()[0]->title, "가짜 트레이");
    f.loop.remove(*quickshell);
    quickshell.reset();
    CHECK(f.loop.runUntil([&] { return next.isWatcher() && next.items().size() == 1; }, 3000));
    f.loop.runFor(500); // the app registers again; still one icon
    CHECK_EQ(next.items().size(), 1u);
    CHECK(!reader.isWatcher());
}

TEST(every_call_is_answered) {
    Fixture f;
    Bus bus(f.apps.reactor);
    int answers = 0;
    std::string error;
    const auto keep = [&](sd_bus_message* reply, const sd_bus_error* e) {
        answers++;
        error = e && e->name ? e->name : "";
        CHECK((reply == nullptr) == (e != nullptr));
    };
    // Never opened
    bus.callSimple("org.freedesktop.DBus", "/", "org.freedesktop.DBus", "GetId", keep);
    CHECK_EQ(answers, 0); // not from inside the call
    CHECK(f.loop.runUntil([&] { return answers == 1; }, 1000));
    CHECK_EQ(error, SD_BUS_ERROR_DISCONNECTED);
    REQUIRE(bus.openSession());
    bus.callSimple("org.freedesktop.DBus", "/", "org.freedesktop.DBus", "GetId", keep);
    CHECK(f.loop.runUntil([&] { return answers == 2; }, 1000));
    CHECK_EQ(error, "");
    bus.close();
    bus.callSimple("org.freedesktop.DBus", "/", "org.freedesktop.DBus", "GetId", keep);
    CHECK(f.loop.runUntil([&] { return answers == 3; }, 1000));
    CHECK_EQ(error, SD_BUS_ERROR_DISCONNECTED);
}

TEST(services_survive_the_bus) {
    Fixture f;
    // A bus of this test's own, which it can take away
    const std::string socket = f.tmp.path + "/bus";
    const auto startBus = [&] {
        const int id = f.apps.runner.stream({"dbus-daemon", "--nofork", "--nopidfile", "--nosyslog",
                                             "--config-file=" OS_SERVICES_TEST_DIR "/bus.conf", "--address=unix:path=" + socket}, {}, {});
        for (int i = 0; i < 150 && !std::filesystem::exists(socket); i++) f.loop.runFor(20);
        f.loop.runFor(100);
        return id;
    };
    int bus = startBus();
    setenv("DBUS_SESSION_BUS_ADDRESS", ("unix:path=" + socket).c_str(), 1);

    NotificationService n(BusRole::ActiveShell);
    MprisService m;
    SniTrayService t(BusRole::ActiveShell);
    for (Service* s : std::initializer_list<Service*>{&n, &m, &t}) f.loop.add(*s);
    CHECK(n.start());
    CHECK(m.start());
    CHECK(t.start());
    f.apps.start({"player", "one", f.log});
    f.apps.start({"tray", f.log});
    CHECK(f.loop.runUntil([&] { return n.isServer() && m.players().size() == 1 && t.items().size() == 1; }, 5000));
    f.run({"notify-send", "이전"});
    CHECK_EQ(n.history().size(), 1u);

    for (int round = 0; round < 2; round++) {
        f.apps.runner.kill(bus);
        CHECK(f.loop.runUntil([&] { return !n.isServer() && m.players().empty() && t.items().empty(); }, 3000));
        CHECK(!m.playPause());
        std::filesystem::remove(socket);
        f.loop.runFor(400); // the first attempt fails
        bus = startBus();
        f.apps.start({"player", "one", f.log});
        f.apps.start({"tray", f.log});
        CHECK(f.loop.runUntil([&] { return n.isServer() && m.players().size() == 1 && t.items().size() == 1; }, 8000));
        f.run({"notify-send", "이후"});
        CHECK_EQ(n.history().size(), size_t(round + 2)); // the old ones are still there
    }
    f.idle();
}

TEST(mpris_players) {
    Fixture f;
    const int one = f.apps.start({"player", "one", f.log});
    f.loop.runFor(600);
    MprisService m;
    f.loop.add(m);
    CHECK(m.start());
    CHECK(f.loop.runUntil([&] { return !m.players().empty(); }, 3000)); // it ran before us
    REQUIRE(m.active());
    CHECK_EQ(m.active()->identity, "Player one");
    CHECK_EQ(m.active()->title, "노래 1");
    CHECK_EQ(m.active()->artist, "가수, B");
    CHECK_EQ(m.active()->lengthUs, 200000000);
    CHECK(m.active()->status == MediaPlayer::Status::Paused);
    CHECK(m.active()->canGoNext && !m.active()->canGoPrevious);

    CHECK(m.playPause());
    CHECK(f.loop.runUntil([&] { return m.active()->playing(); }, 3000));
    f.apps.start({"player", "two", f.log});
    CHECK(f.loop.runUntil([&] { return m.players().size() == 2; }, 3000));
    CHECK_EQ(m.active()->identity, "Player one");
    CHECK(m.playPause("org.mpris.MediaPlayer2.two"));
    CHECK(f.loop.runUntil([&] { return m.active()->identity == "Player two"; }, 3000));
    CHECK(m.next());
    CHECK(f.loop.runUntil([&] { return m.active()->title == "노래 2"; }, 3000));
    CHECK(!m.previous()); // it cannot
    int64_t position = 0;
    m.queryPosition([&](int64_t us) { position = us; });
    CHECK(f.loop.runUntil([&] { return position == 1500000; }, 2000));
    CHECK(m.seekTo(3000000));
    CHECK(f.logs("SetPosition /track/2 3000000"));
    CHECK(m.playPause());
    CHECK(f.loop.runUntil([&] { return m.active()->identity == "Player one"; }, 3000)); // the one still playing
    f.idle();
    f.apps.runner.kill(one);
    CHECK(f.loop.runUntil([&] { return m.players().size() == 1; }, 2000));
    CHECK_EQ(m.active()->identity, "Player two");
}

int main(int argc, char** argv) { return check::runAll(argc, argv); }
