#include "os_services/hyprland_service.hpp"

#include "os_services/json.hpp"
#include "os_services/paths.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <tuple>

namespace os_services {
namespace {

constexpr int kRequestTimeoutMs = 5000;
constexpr const char* kLayouts[] = {"scrolling", "dwindle", "monocle"};

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// "55f4…" or "0x55f4…" -> "0x55f4…"; empty for anything that is not a hexadecimal address, so
// nothing else can reach the Lua code below
std::string normalAddress(std::string_view address) {
    if (address.starts_with("0x")) address.remove_prefix(2);
    if (address.empty() || address.size() > 16) return {};
    for (const char c : address)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return {};
    return "0x" + std::string(address);
}

// Fields of an event: the last one keeps its commas (titles)
std::vector<std::string> fields(std::string_view data, size_t count) {
    std::vector<std::string> out;
    while (out.size() + 1 < count) {
        const size_t comma = data.find(',');
        if (comma == data.npos) break;
        out.emplace_back(data.substr(0, comma));
        data.remove_prefix(comma + 1);
    }
    out.emplace_back(data);
    out.resize(count);
    return out;
}

std::string luaQuote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '\\' || c == '"') (out += '\\') += c;
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c != '\0') out += c;
    }
    return out + "\"";
}

std::string shellQuote(std::string_view text) {
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

// ---- Lua steps, the same ones State.qml runs ----
// `w` is the window, `win` its selector, `run` dispatches. The globals qs_snaps and qs_peek are
// shared with the Quickshell shell, so either one can undo what the other did.

// Hyprland refuses to resize or center maximized windows, and pinned ones can't be parked
constexpr std::string_view kRestore =
    "run(hl.dsp.window.fullscreen_state({ internal = 0, client = 0, action = \"set\", window = win })); "
    "if w.pinned then run(hl.dsp.window.pin({ action = \"off\", window = win })) end; ";

constexpr std::string_view kBringHere =
    "run(hl.dsp.window.move({ workspace = hl.get_active_workspace() or \"1\", window = win, follow = false })); "
    "local sp = hl.get_active_special_workspace(); "
    "if sp then run(hl.dsp.workspace.toggle_special((sp.name:gsub(\"^special:\", \"\")))) end; ";

// bring_to_top only ever raises the focused window, alter_zorder takes a target
constexpr std::string_view kFront =
    "run(hl.dsp.window.alter_zorder({ mode = \"top\", window = win })); "
    "run(hl.dsp.focus({ window = win })); ";

constexpr std::string_view kSnapState =
    "qs_snaps = qs_snaps or {}; "
    "for a in pairs(qs_snaps) do if not hl.get_window(\"address:\" .. a) then qs_snaps[a] = nil end end; "
    "local function box() return { x = w.at.x, y = w.at.y, w = w.size.x, h = w.size.y } end; "
    "local function column() return type(w.layout) == \"table\" and w.layout.column or nil end; "
    "local function place(b) run(hl.dsp.window.resize({ x = b.w, y = b.h, window = win })); "
    "run(hl.dsp.window.move({ x = b.x, y = b.y, window = win })) end; ";

// Not "tile": Hyprland reads an unknown float action as "toggle"
std::string tileSteps() {
    return std::string(kRestore) + "run(hl.dsp.window.float({ action = \"off\", window = win })); ";
}

constexpr std::string_view kShowDesktop =
    "function() "
    "local function run(d) hl.dispatch(d) end; "
    "local ws = hl.get_active_workspace(); if not ws then return end; "
    "local sp = hl.get_active_special_workspace(); "
    "if sp then run(hl.dsp.workspace.toggle_special((sp.name:gsub(\"^special:\", \"\")))) end; "
    "qs_peek = qs_peek or {}; "
    "local PEEK = \"special:desktop-peek\"; "
    "local function sel(a) return \"address:\" .. a end; "
    "local function plain(win) run(hl.dsp.window.fullscreen_state({ internal = 0, client = 0, action = \"set\", window = win })) end; "
    // Tiles in canvas order, then floating windows from bottom to top
    "local list = {}; "
    "for _, w in ipairs(ws:get_windows()) do if w.mapped then "
    "local col = type(w.layout) == \"table\" and w.layout.column or nil; "
    "table.insert(list, { address = w.address, ws = ws.id, floating = w.floating, pinned = w.pinned, active = w.active, "
    "fullscreen = w.fullscreen or 0, client = w.fullscreen_client or 0, "
    "width = col and col.width, order = w.floating and 1e6 - w.focus_history_id or (col and col.index or 0) }) end end; "
    "table.sort(list, function(a, b) return a.order < b.order end); "
    "if #list > 0 then for _, r in ipairs(list) do "
    "local win = sel(r.address); local w = hl.get_window(win); "
    "if w and w.workspace and w.workspace.id == ws.id then "
    "if r.fullscreen ~= 0 then plain(win) end; "
    "if r.pinned then run(hl.dsp.window.pin({ action = \"off\", window = win })) end; "
    "r.x, r.y, r.w, r.h = w.at.x, w.at.y, w.size.x, w.size.y; "
    "run(hl.dsp.window.move({ workspace = PEEK, window = win, follow = false })) end; "
    "table.insert(qs_peek, r) end; return end; "
    // Nothing here: bring back what came from here, and whatever nobody remembers
    "local known, back, keep, active = {}, {}, {}, nil; "
    "for _, r in ipairs(qs_peek) do local w = hl.get_window(sel(r.address)); "
    "if w and w.workspace and w.workspace.name == PEEK and not known[r.address] then known[r.address] = true; "
    "table.insert(r.ws == ws.id and back or keep, r) end end; "
    "for _, w in ipairs(hl.get_windows()) do "
    "if w.workspace and w.workspace.name == PEEK and not known[w.address] then table.insert(back, { address = w.address }) end end; "
    "qs_peek = keep; "
    "for _, r in ipairs(back) do local win = sel(r.address); "
    "run(hl.dsp.window.move({ workspace = ws, window = win, follow = false })); "
    "if r.floating then "
    "run(hl.dsp.window.resize({ x = r.w, y = r.h, window = win })); "
    "run(hl.dsp.window.move({ x = r.x, y = r.y, window = win })); "
    "run(hl.dsp.window.alter_zorder({ mode = \"top\", window = win })); "
    "if r.pinned then run(hl.dsp.window.pin({ action = \"on\", window = win })) end "
    "elseif r.width then run(hl.dsp.focus({ window = win })); run(hl.dsp.layout(\"colresize \" .. r.width)) end; "
    "if r.active or not active then active = r end end; "
    "for _, r in ipairs(back) do if (r.fullscreen or 0) ~= 0 then "
    "run(hl.dsp.window.fullscreen_state({ internal = r.fullscreen, client = r.client, action = \"set\", window = sel(r.address) })) end end; "
    "if active then run(hl.dsp.focus({ window = sel(active.address) })) end end";

HyprWindow parseWindow(const Json& j) {
    HyprWindow w;
    w.address = normalAddress(j["address"].string());
    w.appClass = j["class"].string();
    w.title = j["title"].string();
    w.initialClass = j["initialClass"].string();
    w.stableId = j["stableId"].string();
    w.workspaceId = int(j["workspace"]["id"].integer());
    w.workspaceName = j["workspace"]["name"].string();
    w.monitor = int(j["monitor"].integer(-1));
    const auto pair = [&j](const char* key, int& a, int& b) {
        const auto& items = j[key].items();
        if (items.size() != 2) return;
        a = int(items[0].integer());
        b = int(items[1].integer());
    };
    pair("at", w.x, w.y);
    pair("size", w.width, w.height);
    w.pid = int(j["pid"].integer());
    w.focusHistoryId = int(j["focusHistoryID"].integer(-1));
    w.floating = j["floating"].boolean();
    w.pinned = j["pinned"].boolean();
    w.xwayland = j["xwayland"].boolean();
    const int64_t state = j["fullscreen"].integer(); // bit 0: maximized, bit 1: fullscreen
    w.maximized = state == 1;
    w.fullscreen = state >= 2;
    return w;
}

} // namespace

// One request on .socket.sock: Hyprland answers and closes the connection
struct HyprlandService::Exchange {
    explicit Exchange(Reactor& reactor) : socket(reactor) {}
    UnixSocket socket;
    std::string received;
    Reply reply;
    Reactor::Id timeout = 0;
};

HyprlandService::HyprlandService() : HyprlandService(Options{}) {}

HyprlandService::HyprlandService(Options options) : options_(std::move(options)) {
    if (options_.runtimeDir.empty()) options_.runtimeDir = paths::runtimeDir();
    if (options_.signature.empty()) options_.signature = envOr("HYPRLAND_INSTANCE_SIGNATURE", "");
    for (int i = 0; i < kUserWorkspaces; i++) {
        user_[size_t(i)].id = i + 1;
        user_[size_t(i)].name = std::to_string(i + 1);
    }
    events_.onData = [this](std::string_view data) {
        lines_.append(data, [this](std::string_view line) { onEvent(line); });
    };
    events_.onClosed = [this] {
        lines_.clear();
        ready_ = false;
        changed.emit();
        scheduleReconnect();
    };
}

HyprlandService::~HyprlandService() = default;

std::string HyprlandService::socketPath(const char* file) const {
    return options_.runtimeDir + "/hypr/" + options_.signature + "/" + file;
}

bool HyprlandService::start() {
    if (options_.signature.empty() || !events_.connect(socketPath(".socket2.sock"))) return false;
    reconnectDelay_ = 250;
    request("j/status", [this](bool ok, const std::string& reply) {
        const auto json = ok ? Json::parse(reply) : std::nullopt;
        if (json && (*json)["configProvider"].isString()) lua_ = (*json)["configProvider"].string() == "lua";
    });
    refresh();
    return true;
}

// The shell normally dies with its compositor. A handful of attempts covers a socket that broke for
// another reason, and then this stays quiet.
void HyprlandService::scheduleReconnect() {
    if (reconnectDelay_ > 8000) return;
    reactor_.cancel(reconnectTimer_);
    reconnectTimer_ = reactor_.after(reconnectDelay_, [this] {
        const int delay = reconnectDelay_ * 2;
        if (start()) return;
        reconnectDelay_ = delay;
        scheduleReconnect();
    });
}

void HyprlandService::request(const std::string& request, Reply reply) {
    const uint64_t id = ++lastExchange_;
    auto exchange = std::make_unique<Exchange>(reactor_);
    Exchange* e = exchange.get();
    e->reply = std::move(reply);
    e->socket.onData = [e](std::string_view data) { e->received.append(data); };
    e->socket.onClosed = [this, id] {
        const auto it = exchanges_.find(id);
        if (it == exchanges_.end()) return;
        std::shared_ptr<Exchange> done = std::move(it->second);
        exchanges_.erase(it);
        reactor_.cancel(done->timeout);
        reactor_.post([done] {}); // frees it once its own callback has returned
        if (done->reply) done->reply(!done->received.empty(), done->received);
    };
    e->timeout = reactor_.after(kRequestTimeoutMs, [e] {
        e->received.clear();
        e->socket.close();
        if (const auto closed = e->socket.onClosed) closed();
    });
    const bool connected = e->socket.connect(socketPath(".socket.sock"));
    exchanges_[id] = std::move(exchange);
    if (connected) e->socket.send(request);
    else reactor_.post([this, id] {
        if (const auto it = exchanges_.find(id); it != exchanges_.end())
            if (const auto closed = it->second->socket.onClosed) closed();
    });
}

void HyprlandService::dispatchLua(const std::string& expression, Reply reply) {
    request("dispatch " + expression, [this, reply = std::move(reply)](bool ok, const std::string& answer) {
        const bool accepted = ok && trim(answer) == "ok";
        if (reply) reply(accepted, answer);
        if (accepted) refreshSoon(); // a move or resize alone causes no event
        else actionFailed.emit(ok ? answer : "Hyprland did not answer");
    });
}

// ---- State ----

void HyprlandService::onEvent(std::string_view line) {
    const size_t at = line.find(">>");
    if (at == line.npos) return;
    const std::string name(line.substr(0, at)), data(line.substr(at + 2));

    if (name == "windowtitlev2") {
        const auto f = fields(data, 2);
        if (HyprWindow* w = find(f[0]); w && w->title != f[1]) {
            w->title = f[1];
            notifySoon();
        }
    } else if (name == "activewindowv2") {
        active_ = normalAddress(data);
        if (HyprWindow* w = find(active_)) w->urgent = false;
        refreshSoon(); // the focus history of the other windows moved too
        notifySoon();
    } else if (name == "openwindow") {
        const auto f = fields(data, 4);
        const std::string cls = toLowerAscii(f[2]);
        const int64_t now = nowMs();
        std::erase_if(pendingFloats_, [now](const PendingFloat& p) { return p.until <= now; });
        const auto hit = std::find_if(pendingFloats_.begin(), pendingFloats_.end(), [&cls](const PendingFloat& p) {
            return std::find(p.classes.begin(), p.classes.end(), cls) != p.classes.end();
        });
        if (hit != pendingFloats_.end()) {
            pendingFloats_.erase(hit);
            windowLua(normalAddress(f[0]), "if not w.floating then " + miniSteps() + std::string(kFront) + "end;");
        }
        refreshSoon();
    } else if (name == "closewindow") {
        const std::string address = normalAddress(data);
        // The refresh that follows compares against this state and finds nothing new, so the news goes out here
        if (std::erase_if(windows_, [&address](const HyprWindow& w) { return w.address == address; }) > 0) {
            rebuildWorkspaces();
            notifySoon();
        }
        if (active_ == address) active_.clear();
        refreshSoon();
    } else if (name == "movewindowv2") {
        // Drags and keybinds park windows without going through parkToBubble()
        const auto f = fields(data, 3);
        if (f[2] == "special:bubble") lastBubbled_ = normalAddress(f[0]);
        refreshSoon();
    } else if (name == "changefloatingmode") {
        const auto f = fields(data, 2);
        if (HyprWindow* w = find(f[0]); w && w->floating != (f[1] == "1")) {
            w->floating = f[1] == "1";
            notifySoon();
        }
        refreshSoon();
    } else if (name == "urgent") {
        if (HyprWindow* w = find(data)) w->urgent = true;
        rebuildWorkspaces();
        notifySoon();
    } else if (name == "configreloaded") {
        refreshSoon();
        request("j/status", [this](bool ok, const std::string& reply) {
            const auto json = ok ? Json::parse(reply) : std::nullopt;
            if (json && (*json)["configProvider"].isString()) lua_ = (*json)["configProvider"].string() == "lua";
        });
    } else if (name == "fullscreen" || name == "pin" || name == "minimized" || name == "togglegroup"
               || name == "moveintogroup" || name == "moveoutofgroup" || name.starts_with("workspace")
               || name.starts_with("focusedmon") || name.starts_with("createworkspace")
               || name.starts_with("destroyworkspace") || name.starts_with("moveworkspace")
               || name.starts_with("renameworkspace") || name.starts_with("activespecial")
               || name.starts_with("monitoradded") || name.starts_with("monitorremoved")) {
        refreshSoon();
    }
    event.emit(name, data);
}

// Events come in bursts: one refresh after a few milliseconds covers them all
void HyprlandService::refreshSoon() {
    dirty_ = true;
    if (refreshing_ || refreshTimer_) return;
    refreshTimer_ = reactor_.after(8, [this] {
        refreshTimer_ = 0;
        refresh();
    });
}

void HyprlandService::refresh() {
    if (refreshing_) return;
    refreshing_ = true;
    dirty_ = false;
    struct Pending {
        std::string replies[4];
        int left = 4;
        bool ok = true;
    };
    const auto pending = std::make_shared<Pending>();
    static constexpr const char* kRequests[] = {"j/clients", "j/workspaces", "j/monitors", "j/getoption general:layout"};
    for (size_t i = 0; i < 4; i++) {
        request(kRequests[i], [this, pending, i](bool ok, const std::string& reply) {
            pending->replies[i] = reply;
            pending->ok = pending->ok && ok;
            if (--pending->left > 0) return;
            refreshing_ = false;
            if (pending->ok) {
                if (const auto option = Json::parse(pending->replies[3]);
                    option && !(*option)["str"].string().empty())
                    layout_ = (*option)["str"].string();
                applyState(pending->replies[0], pending->replies[1], pending->replies[2]);
            }
            if (dirty_) refreshSoon();
        });
    }
}

void HyprlandService::applyState(const std::string& clients, const std::string& workspaces,
                                 const std::string& monitors) {
    const auto snapshot = [this] { return std::tuple(windows_, monitors_, user_, agents_, focusedWorkspace_, active_); };
    const auto before = snapshot();
    const auto c = Json::parse(clients), w = Json::parse(workspaces), m = Json::parse(monitors);
    if (!c || !w || !m) return;

    std::vector<HyprWindow> next;
    for (const Json& j : c->items()) {
        if (!j["mapped"].boolean(true)) continue;
        HyprWindow window = parseWindow(j);
        if (window.address.empty()) continue;
        if (const HyprWindow* before = this->window(window.address)) window.urgent = before->urgent;
        next.push_back(std::move(window));
    }
    windows_ = std::move(next);

    monitors_.clear();
    for (const Json& j : m->items()) {
        HyprMonitor monitor;
        monitor.id = int(j["id"].integer());
        monitor.name = j["name"].string();
        monitor.x = int(j["x"].integer());
        monitor.y = int(j["y"].integer());
        monitor.width = int(j["width"].integer());
        monitor.height = int(j["height"].integer());
        monitor.scale = j["scale"].number(1);
        monitor.transform = int(j["transform"].integer());
        monitor.focused = j["focused"].boolean();
        monitor.activeWorkspace = int(j["activeWorkspace"]["id"].integer());
        monitor.specialWorkspace = j["specialWorkspace"]["name"].string();
        monitors_.push_back(std::move(monitor));
    }

    all_.clear();
    for (const Json& j : w->items()) {
        WorkspaceInfo info;
        info.id = int(j["id"].integer());
        info.name = j["name"].string();
        info.monitor = j["monitor"].string();
        all_.push_back(std::move(info));
    }

    rebuildWorkspaces();
    // The history knows the focus even when no focus event has arrived yet
    if (!ready_ || !find(active_)) {
        active_.clear();
        for (const HyprWindow& window : windows_)
            if (window.focusHistoryId == 0 && window.workspaceId == focusedWorkspace_) active_ = window.address;
    }
    const bool first = !ready_;
    ready_ = true;
    if (first || snapshot() != before) changed.emit();
}

void HyprlandService::rebuildWorkspaces() {
    focusedWorkspace_ = 0;
    for (const HyprMonitor& m : monitors_)
        if (m.focused) focusedWorkspace_ = m.activeWorkspace;
    const auto fill = [this](WorkspaceInfo& info) {
        info.windows = 0;
        info.urgent = false;
        for (const HyprWindow& w : windows_) {
            if (w.workspaceId != info.id) continue;
            info.windows++;
            info.urgent = info.urgent || w.urgent;
        }
        info.focused = info.id == focusedWorkspace_;
        info.visible = std::any_of(monitors_.begin(), monitors_.end(),
                                   [&info](const HyprMonitor& m) { return m.activeWorkspace == info.id; });
    };
    for (WorkspaceInfo& info : user_) {
        info.monitor.clear();
        for (const WorkspaceInfo& known : all_)
            if (known.id == info.id) info = known;
        fill(info);
    }
    agents_.clear();
    for (const WorkspaceInfo& known : all_)
        if (known.id >= kAgentSpaceFirst && known.id <= kAgentSpaceLast) agents_.push_back(known);
    std::sort(agents_.begin(), agents_.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    for (WorkspaceInfo& info : agents_) fill(info);
}

void HyprlandService::notifySoon() {
    if (notifyTimer_) return;
    notifyTimer_ = reactor_.after(0, [this] {
        notifyTimer_ = 0;
        changed.emit();
    });
}

HyprWindow* HyprlandService::find(std::string_view address) {
    return const_cast<HyprWindow*>(window(address));
}

const HyprWindow* HyprlandService::window(std::string_view address) const {
    const std::string wanted = normalAddress(address);
    for (const HyprWindow& w : windows_)
        if (w.address == wanted) return &w;
    return nullptr;
}

std::vector<const HyprWindow*> HyprlandService::windowsOn(int workspace) const {
    std::vector<const HyprWindow*> out;
    for (const HyprWindow& w : windows_)
        if (w.workspaceId == workspace) out.push_back(&w);
    return out;
}

const HyprWindow* HyprlandService::activeWindow() const {
    const HyprWindow* w = active_.empty() ? nullptr : window(active_);
    return w && !w->parked() && !w->peeked() ? w : nullptr;
}

std::vector<const HyprWindow*> HyprlandService::bubbleWindows() const {
    std::vector<const HyprWindow*> out;
    for (const HyprWindow& w : windows_)
        if (w.parked()) out.push_back(&w);
    return out;
}

bool HyprlandService::workspaceHasWindows() const {
    return focusedWorkspace_ != 0
        && std::any_of(windows_.begin(), windows_.end(),
                       [this](const HyprWindow& w) { return w.workspaceId == focusedWorkspace_; });
}

// ---- Actions ----

const HyprWindow* HyprlandService::target(std::string_view address) const {
    return address.empty() ? activeWindow() : window(address);
}

// All steps on one window in a single request, so no half-applied state is ever drawn
void HyprlandService::windowLua(const std::string& address, const std::string& steps) {
    dispatchLua("function() local win = \"address:" + address
                + "\"; local w = hl.get_window(win); if not w then return end; "
                  "local function run(d) hl.dispatch(d) end; "
                + steps + " end");
}

std::string HyprlandService::miniSteps() const {
    return std::string(kRestore)
        + "run(hl.dsp.window.float({ action = \"on\", window = win })); "
          "local m = w.monitor or hl.get_active_monitor(); "
          "local mw, mh = m.width / m.scale, m.height / m.scale; "
          "if m.transform % 2 == 1 then mw, mh = mh, mw end; "
          "run(hl.dsp.window.resize({ x = math.floor(mw * 0.64), y = math.floor(mh * 0.7), window = win })); "
          "run(hl.dsp.window.center({ window = win })); ";
}

bool HyprlandService::focusWorkspace(int workspace) {
    if (workspace < 1) return false;
    const std::string id = std::to_string(workspace);
    dispatchLua(lua_ ? "hl.dsp.focus({ workspace = \"" + id + "\" })" : "workspace " + id);
    return true;
}

bool HyprlandService::focusWindow(std::string_view address) {
    const HyprWindow* w = window(address);
    if (!w) return false;
    // Focusing these in place would open their special workspace over the whole screen
    if (w->parked()) return unparkBubble(address, true);
    if (w->peeked()) {
        windowLua(w->address, std::string(kBringHere) + std::string(kFront));
        return true;
    }
    dispatchLua(lua_ ? "hl.dsp.focus({ window = \"address:" + w->address + "\" })" : "focuswindow address:" + w->address);
    return true;
}

bool HyprlandService::closeWindow(std::string_view address) {
    const HyprWindow* w = target(address);
    if (!w) return false;
    dispatchLua(lua_ ? "hl.dsp.window.close({ window = \"address:" + w->address + "\" })"
                     : "closewindow address:" + w->address);
    return true;
}

bool HyprlandService::moveWindowToWorkspace(std::string_view address, int workspace) {
    const HyprWindow* w = target(address);
    if (!w || workspace < 1) return false;
    const std::string id = std::to_string(workspace);
    dispatchLua(lua_ ? "hl.dsp.window.move({ workspace = " + id + ", window = \"address:" + w->address
                        + "\", follow = false })"
                     : "movetoworkspacesilent " + id + ",address:" + w->address);
    return true;
}

bool HyprlandService::snapWindow(std::string_view zone) {
    static constexpr std::pair<std::string_view, SnapZone> kNames[] = {
        {"left", SnapZone::Left}, {"right", SnapZone::Right}, {"top-left", SnapZone::TopLeft},
        {"top-right", SnapZone::TopRight}, {"bottom-left", SnapZone::BottomLeft},
        {"bottom-right", SnapZone::BottomRight}, {"center", SnapZone::Center}, {"maximize", SnapZone::Maximize},
        {"top", SnapZone::Maximize}, {"restore", SnapZone::Restore}};
    for (const auto& [name, value] : kNames)
        if (name == zone) return snapWindow(value);
    return false;
}

bool HyprlandService::snapWindow(SnapZone zone, std::string_view address) {
    const HyprWindow* w = target(address);
    if (!w || !lua_) return false;
    const std::string restore(kRestore), front(kFront), state(kSnapState);
    if (zone == SnapZone::Maximize) {
        // Hyprland's own maximized state: fills the work area, and survives layout changes
        windowLua(w->address, "run(hl.dsp.window.fullscreen_state({ internal = 1, client = 1, action = \"set\", window = win })); " + front);
        return true;
    }
    if (zone == SnapZone::Restore) {
        windowLua(w->address, state + "local s = qs_snaps[w.address]; "
            "if (w.fullscreen or 0) ~= 0 then " + restore
            + "elseif not w.floating then qs_snaps[w.address] = nil; "
              "elseif s and s.from.floating then qs_snaps[w.address] = nil; place(s.from); "
              "else qs_snaps[w.address] = nil; " + tileSteps()
            // Back to its old slot and width. Layout messages act on the focused window.
            + "if not w.active then run(hl.dsp.focus({ window = win })) end; "
              "local col = column(); if s and col and s.from.width and w.active then "
              "local last = 0; for _, o in ipairs(w.workspace:get_windows()) do "
              "local c = type(o.layout) == \"table\" and o.layout.column; if c then last = math.max(last, c.index) end end; "
              "local slot, at = math.min(s.from.index, last), col.index; "
              "for _ = 1, at - slot do run(hl.dsp.layout(\"swapcol l\")) end; "
              "for _ = 1, slot - at do run(hl.dsp.layout(\"swapcol r\")) end; "
              "run(hl.dsp.layout(\"colresize \" .. s.from.width)) end end; ");
        return true;
    }
    // x, y, width and height as shares of the work area
    const char* share = zone == SnapZone::Left ? "0, 0, 0.5, 1"
        : zone == SnapZone::Right              ? "0.5, 0, 0.5, 1"
        : zone == SnapZone::TopLeft            ? "0, 0, 0.5, 0.5"
        : zone == SnapZone::TopRight           ? "0.5, 0, 0.5, 0.5"
        : zone == SnapZone::BottomLeft         ? "0, 0.5, 0.5, 0.5"
        : zone == SnapZone::BottomRight        ? "0.5, 0.5, 0.5, 0.5"
                                               : "0.17, 0.13, 0.66, 0.74";
    windowLua(w->address, state + restore
        // Snapping on from one zone to the next keeps the original place
        + "local s, b, col = qs_snaps[w.address], box(), column(); "
          "local same = s and w.floating; "
          "if same then for k, v in pairs(s.to) do same = same and math.abs(v - b[k]) <= 2 end end; "
          "if not same then s = { from = b }; b.floating = w.floating; "
          "if col then b.width, b.index = col.width, col.index end end; "
          "local m = w.monitor or hl.get_active_monitor(); "
          "local mw, mh = m.width / m.scale, m.height / m.scale; "
          "if m.transform % 2 == 1 then mw, mh = mh, mw end; "
          "local ax, ay = m.x + " + std::to_string(reserved_.left) + ", m.y + " + std::to_string(reserved_.top) + "; "
          "local aw, ah = mw - " + std::to_string(reserved_.left + reserved_.right)
        + ", mh - " + std::to_string(reserved_.top + reserved_.bottom) + "; "
          "local zx, zy, zw, zh = " + share + "; "
          // Round the edges and not the sizes, so neighbours meet without a gap
          "local x0, y0 = math.floor(ax + aw * zx + 0.5), math.floor(ay + ah * zy + 0.5); "
          "local x1, y1 = math.floor(ax + aw * (zx + zw) + 0.5), math.floor(ay + ah * (zy + zh) + 0.5); "
          "run(hl.dsp.window.float({ action = \"on\", window = win })); "
          "place({ x = x0, y = y0, w = x1 - x0, h = y1 - y0 }); "
          "s.to = box(); qs_snaps[w.address] = s; " + front);
    return true;
}

bool HyprlandService::toggleShowDesktop() {
    if (!lua_) return false;
    dispatchLua(std::string(kShowDesktop));
    return true;
}

bool HyprlandService::toggleFloating(std::string_view address) {
    const HyprWindow* w = target(address);
    if (!w || !lua_) return false;
    windowLua(w->address, "if w.floating then " + tileSteps() + "else " + miniSteps() + std::string(kFront) + "end;");
    return true;
}

// Scrolling: 50 -> 75 -> 100% column width. Dwindle and monocle: toggle maximize.
bool HyprlandService::cycleWindowWidth(std::string_view address) {
    const HyprWindow* w = target(address);
    if (!w || !lua_) return false;
    // Layout messages always act on the focused window
    std::string steps = "if not w.active then run(hl.dsp.focus({ window = win })) end; ";
    if (layout_ == "scrolling") {
        // Skip a lone column: the change would be invisible now and surprising once a tile joins it
        steps += std::string(kRestore)
            + "local col = w.layout and w.layout.column; "
              "local lone = hl.get_config(\"scrolling:fullscreen_on_one_column\"); "
              "for _, o in ipairs(w.workspace:get_windows()) do local c = o.layout and o.layout.column; "
              "if c and col and c.index ~= col.index then lone = false end end; "
              "if not lone then run(hl.dsp.layout(\"colresize +conf\")) end; ";
    } else {
        steps += "run(hl.dsp.window.fullscreen({ mode = 1, window = win })); ";
    }
    windowLua(w->address, steps);
    return true;
}

bool HyprlandService::parkToBubble(std::string_view address) {
    const HyprWindow* w = target(address);
    if (!w || !lua_) return false;
    lastBubbled_ = w->address;
    windowLua(w->address, std::string(kRestore)
        + "run(hl.dsp.window.move({ workspace = \"special:bubble\", window = win, follow = false })); ");
    return true;
}

bool HyprlandService::unparkBubble(std::string_view address, bool floating) {
    const HyprWindow* w = window(address);
    if (!w || !lua_) return false;
    windowLua(w->address, std::string(kBringHere) + (floating ? miniSteps() : tileSteps()) + std::string(kFront));
    return true;
}

bool HyprlandService::popLastBubble() {
    const auto parked = bubbleWindows();
    if (parked.empty()) return false;
    const HyprWindow* last = window(lastBubbled_);
    return unparkBubble(last && last->parked() ? last->address : parked.back()->address, true);
}

bool HyprlandService::bringToCurrentSpace(std::string_view address) {
    const HyprWindow* w = window(address);
    if (!w || !lua_) return false;
    windowLua(w->address, std::string(kBringHere) + miniSteps() + std::string(kFront));
    return true;
}

bool HyprlandService::summonFloating(std::string_view address) {
    const HyprWindow* w = window(address);
    if (!w || !lua_) return false;
    if (w->parked()) return unparkBubble(address, true);
    windowLua(w->address, std::string(kBringHere) + "if not w.floating then " + miniSteps() + "end; " + std::string(kFront));
    return true;
}

void HyprlandService::setLayout(const std::string& layout) {
    if (std::find(std::begin(kLayouts), std::end(kLayouts), layout) == std::end(kLayouts)) return;
    layout_ = layout;
    // A Lua config has no `keyword`
    request(lua_ ? "eval hl.config({ general = { layout = \"" + layout + "\" } })" : "keyword general:layout " + layout,
            [this](bool ok, const std::string& reply) {
                if (!ok || trim(reply) != "ok") actionFailed.emit(reply);
                refreshSoon();
            });
    notifySoon();
}

void HyprlandService::cycleLayout() {
    size_t at = 0;
    while (at < std::size(kLayouts) && layout_ != kLayouts[at]) at++;
    setLayout(kLayouts[(at + 1) % std::size(kLayouts)]);
}

bool HyprlandService::launch(const DesktopApp& app, const std::vector<std::string>& argv, LaunchMode mode) {
    if (!lua_ || !connected() || argv.empty() || mode == LaunchMode::Default) return false;
    // Hyprland's own environment differs from this shell's; carry over what Korean input and Firefox
    // depend on, so an app behaves the same however it was launched. env wants options first.
    std::string unset, set;
    for (const char* key : {"QT_IM_MODULE", "QT_IM_MODULES", "GTK_IM_MODULE", "XMODIFIERS", "MOZ_ENABLE_WAYLAND"}) {
        if (const std::string value = envOr(key, ""); value.empty()) unset += std::string(" -u ") + key;
        else set += " " + shellQuote(std::string(key) + "=" + value);
    }
    std::string command = app.workingDirectory.empty() ? "" : "cd " + shellQuote(app.workingDirectory) + "; ";
    command += "exec env" + unset + set;
    for (const std::string& arg : argv) command += " " + shellQuote(arg);
    const char* rules = mode == LaunchMode::Tiled
        ? "{ tile = true }"
        : "{ float = true, center = true, size = { \"monitor_w*0.64\", \"monitor_h*0.7\" } }";
    dispatchLua("hl.dsp.exec_cmd(" + luaQuote(command) + ", " + rules + ")");
    if (mode == LaunchMode::Floating) {
        // An app that is already running opens the window from its old process, which the rules above
        // can't match. Remember its class and float that window as soon as it opens.
        PendingFloat pending{{}, nowMs() + 10000};
        const std::vector<std::string> own = app.command();
        const std::string program = own.empty() ? "" : std::filesystem::path(own[0]).filename().string();
        for (const std::string& name : {app.id, app.startupWmClass, program})
            if (!name.empty()) pending.classes.push_back(toLowerAscii(name));
        pendingFloats_.push_back(std::move(pending));
    }
    return true;
}

} // namespace os_services
