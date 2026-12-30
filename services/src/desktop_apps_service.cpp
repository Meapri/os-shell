#include "os_services/desktop_apps_service.hpp"

#include "os_services/hangul.hpp"
#include "os_services/json.hpp"
#include "os_services/paths.hpp"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <set>

namespace os_services {
namespace {

namespace fs = std::filesystem;

constexpr size_t kHistoryMax = 80;

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Korean names people type for apps whose desktop files have none
struct AliasEntry {
    std::string_view id; // compared with the start of the lower-case desktop id
    std::vector<std::string_view> names;
};
const std::vector<AliasEntry>& aliasTable() {
    static const std::vector<AliasEntry> table{
        {"firefox", {"파이어폭스", "불여우"}},
        {"org.mozilla.firefox", {"파이어폭스", "불여우"}},
        {"google-chrome", {"크롬", "구글 크롬"}},
        {"chromium", {"크로미움"}},
        {"microsoft-edge", {"엣지", "마이크로소프트 엣지"}},
        {"brave", {"브레이브"}},
        {"kitty", {"키티", "터미널"}},
        {"alacritty", {"알라크리티", "터미널"}},
        {"org.kde.dolphin", {"돌핀", "파일", "파일 관리자"}},
        {"org.gnome.nautilus", {"노틸러스", "파일"}},
        {"com.t3tools.t3code", {"티쓰리 코드", "티삼 코드"}},
        {"t3code", {"티쓰리 코드", "티삼 코드"}},
        {"code", {"비주얼 스튜디오 코드", "브이에스 코드"}},
        {"visual-studio-code", {"비주얼 스튜디오 코드", "브이에스 코드"}},
        {"discord", {"디스코드"}},
        {"com.discordapp.discord", {"디스코드"}},
        {"steam", {"스팀"}},
        {"spotify", {"스포티파이"}},
        {"com.spotify.client", {"스포티파이"}},
        {"slack", {"슬랙"}},
        {"com.slack.slack", {"슬랙"}},
        {"org.telegram.desktop", {"텔레그램"}},
        {"obsidian", {"옵시디언"}},
        {"notion", {"노션"}},
        {"figma", {"피그마"}},
        {"zoom", {"줌"}},
        {"gimp", {"김프"}},
        {"org.inkscape.inkscape", {"잉크스케이프"}},
        {"blender", {"블렌더"}},
        {"com.obsproject.studio", {"오비에스"}},
        {"vlc", {"브이엘씨"}},
        {"mpv", {"엠피브이"}},
        {"libreoffice", {"리브레오피스"}},
        {"thunderbird", {"썬더버드"}},
        {"org.pulseaudio.pavucontrol", {"볼륨 조절", "사운드 설정"}},
    };
    return table;
}

// "Name[ko_KR]" beats "Name[ko]" beats "Name"
int localeRank(std::string_view tag, std::string_view locale) {
    locale = locale.substr(0, locale.find_first_of(".@"));
    if (tag == locale) return 2;
    return tag == locale.substr(0, locale.find('_')) ? 1 : -1;
}

std::string unescape(std::string_view value) {
    std::string out;
    for (size_t i = 0; i < value.size(); i++) {
        if (value[i] != '\\' || i + 1 == value.size()) {
            out += value[i];
            continue;
        }
        switch (const char c = value[++i]) {
        case 's': out += ' '; break;
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case '\\': out += '\\'; break;
        default: out += '\\'; out += c;
        }
    }
    return out;
}

std::vector<std::string> list(std::string_view value) {
    std::vector<std::string> out;
    std::string item;
    for (size_t i = 0; i < value.size(); i++) {
        if (value[i] == '\\' && i + 1 < value.size() && value[i + 1] == ';') {
            item += ';';
            i++;
        } else if (value[i] == ';') {
            if (!trim(item).empty()) out.push_back(unescape(trim(item)));
            item.clear();
        } else {
            item += value[i];
        }
    }
    if (!trim(item).empty()) out.push_back(unescape(trim(item)));
    return out;
}

bool inPath(const std::string& program) {
    if (program.find('/') != program.npos) return access(program.c_str(), X_OK) == 0;
    for (const std::string& dir : split(envOr("PATH", "/usr/bin"), ':'))
        if (access((dir + "/" + program).c_str(), X_OK) == 0) return true;
    return false;
}

struct Section {
    std::map<std::string, std::pair<int, std::string>, std::less<>> values; // key -> rank, raw value

    std::string raw(std::string_view key) const {
        const auto it = values.find(key);
        return it == values.end() ? "" : it->second.second;
    }
    std::string text(std::string_view key) const { return unescape(raw(key)); }
    bool flag(std::string_view key) const { return raw(key) == "true" || raw(key) == "1"; }
};

} // namespace

struct DesktopAppsService::Indexed {
    DesktopApp app;
    std::u32string name, plainName, generic, id, comment;
    std::vector<std::u32string> keywords, aliases;
};

std::vector<std::string> DesktopApp::command() const {
    return DesktopAppsService::parseExec(exec, this);
}

std::optional<DesktopApp> DesktopAppsService::parse(std::string_view text, std::string id, std::string_view locale) {
    std::map<std::string, Section, std::less<>> sections;
    std::map<std::string, std::string> unlocalized;
    Section* section = nullptr;
    std::string sectionName;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            sectionName = line.substr(1, line.find(']') - 1);
            section = &sections[sectionName];
            continue;
        }
        const size_t eq = line.find('=');
        if (!section || eq == line.npos) continue;
        std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));
        int rank = 0;
        if (const size_t bracket = key.find('['); bracket != key.npos && key.back() == ']') {
            rank = localeRank(key.substr(bracket + 1, key.size() - bracket - 2), locale);
            if (rank < 0) continue;
            key = key.substr(0, bracket);
        } else if (key == "Name" && sectionName == "Desktop Entry") {
            unlocalized["Name"] = unescape(value);
        }
        auto [it, inserted] = section->values.try_emplace(std::string(key), rank, value);
        if (!inserted && rank > it->second.first) it->second = {rank, std::string(value)};
    }
    const auto main = sections.find("Desktop Entry");
    if (main == sections.end()) return {};
    const Section& entry = main->second;
    if (const std::string type = entry.raw("Type"); !type.empty() && type != "Application") return {};

    DesktopApp app;
    app.id = std::move(id);
    app.name = entry.text("Name");
    app.unlocalizedName = unlocalized["Name"];
    app.genericName = entry.text("GenericName");
    app.comment = entry.text("Comment");
    app.exec = entry.text("Exec");
    app.icon = entry.text("Icon");
    app.startupWmClass = entry.text("StartupWMClass");
    app.workingDirectory = entry.text("Path");
    app.categories = list(entry.raw("Categories"));
    app.keywords = list(entry.raw("Keywords"));
    app.terminal = entry.flag("Terminal");
    app.noDisplay = entry.flag("NoDisplay") || entry.flag("Hidden");
    if (app.name.empty()) return {};

    const std::vector<std::string> desktops = split(envOr("XDG_CURRENT_DESKTOP", ""), ':');
    const auto lists = [&](std::string_view key) {
        for (const std::string& d : list(entry.raw(key)))
            if (std::find(desktops.begin(), desktops.end(), d) != desktops.end()) return true;
        return false;
    };
    if (!entry.raw("OnlyShowIn").empty() && !lists("OnlyShowIn")) app.noDisplay = true;
    if (lists("NotShowIn")) app.noDisplay = true;
    if (const std::string program = entry.text("TryExec"); !program.empty() && !inPath(program)) app.noDisplay = true;

    for (const std::string& action : list(entry.raw("Actions"))) {
        const auto it = sections.find("Desktop Action " + action);
        if (it == sections.end() || it->second.raw("Exec").empty()) continue;
        app.actions.push_back({action, it->second.text("Name"), it->second.text("Icon"), it->second.text("Exec")});
    }
    return app;
}

std::vector<std::string> DesktopAppsService::parseExec(std::string_view exec, const DesktopApp* app) {
    std::vector<std::string> out;
    std::string word;
    bool started = false, quoted = false, literal = false;
    const auto finish = [&] {
        if (started && (literal || !word.empty())) out.push_back(word);
        word.clear();
        started = literal = false;
    };
    for (size_t i = 0; i < exec.size(); i++) {
        const char c = exec[i];
        if (quoted) {
            if (c == '"') {
                quoted = false;
            } else if (c == '\\' && i + 1 < exec.size()) {
                word += exec[++i];
            } else {
                word += c;
            }
        } else if (c == '"') {
            quoted = started = literal = true;
        } else if (c == ' ' || c == '\t' || c == '\n') {
            finish();
        } else if (c == '%' && i + 1 < exec.size()) {
            started = true;
            switch (exec[++i]) {
            case '%': word += '%'; break;
            case 'c': if (app) word += app->name; break;
            case 'k': if (app) word += app->path; break;
            case 'i':
                if (app && !app->icon.empty()) {
                    word.clear();
                    out.push_back("--icon");
                    word = app->icon;
                }
                break;
            default: break; // files and URLs: nothing to open; the rest is deprecated
            }
        } else if (c == '\\' && i + 1 < exec.size()) {
            started = true;
            word += exec[++i];
        } else {
            started = true;
            word += c;
        }
    }
    finish();
    return out;
}

DesktopAppsService::DesktopAppsService() : DesktopAppsService(Options{}) {}

DesktopAppsService::DesktopAppsService(Options options) : options_(std::move(options)), icons_(options_.iconTheme) {
    if (options_.applicationDirs.empty())
        for (const std::string& dir : paths::dataDirs()) options_.applicationDirs.push_back(dir + "/applications");
    if (options_.locale.empty())
        options_.locale = envOr("LC_ALL", envOr("LC_MESSAGES", envOr("LANG", "C")));
    if (options_.historyPath.empty()) options_.historyPath = paths::stateDir() + "/quickshell-launcher-history.json";
    if (options_.pinnedPath.empty()) options_.pinnedPath = paths::stateDir() + "/os-shell-pinned.json";
}

DesktopAppsService::~DesktopAppsService() = default;

void DesktopAppsService::start() {
    loadHistory();
    loadPinned();
    rescan();
    for (const std::string& dir : options_.applicationDirs) {
        watcher_.add(dir, [this](const std::string& name) {
            if (name.ends_with(".desktop") || name.empty()) scheduleRescan();
        });
    }
    const auto themeFile = [this](const std::string& name) {
        if (name == "settings.ini" && icons_.reload()) iconThemeChanged.emit();
    };
    watcher_.add(paths::configDir() + "/gtk-3.0", themeFile);
    // The Start menu of the running shell writes the same history
    const fs::path history(options_.historyPath);
    watcher_.add(history.parent_path(), [this, file = history.filename().string()](const std::string& name) {
        if (name == file) loadHistory();
    });
}

// A package install touches many files; scan once when it settles
void DesktopAppsService::scheduleRescan() {
    reactor_.cancel(rescanTimer_);
    rescanTimer_ = reactor_.after(120, [this] {
        rescan();
        changed.emit();
    });
}

void DesktopAppsService::rescan() {
    std::vector<std::unique_ptr<Indexed>> found;
    std::set<std::string> seen;
    for (const std::string& root : options_.applicationDirs) {
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::follow_directory_symlink
                                                      | fs::directory_options::skip_permission_denied, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > 4) {
                it.disable_recursion_pending();
                continue;
            }
            if (it->path().extension() != ".desktop") continue;
            std::string id = it->path().lexically_relative(root).string();
            id.resize(id.size() - 8);
            std::replace(id.begin(), id.end(), '/', '-');
            if (seen.contains(id)) continue; // the user's own copy wins, also to hide an app
            const auto text = readFile(it->path());
            if (!text) continue;
            auto app = parse(*text, id, options_.locale);
            seen.insert(id);
            if (!app) continue;
            app->path = it->path();
            auto entry = std::make_unique<Indexed>();
            entry->name = normalizeForSearch(app->name);
            entry->plainName = normalizeForSearch(app->unlocalizedName);
            entry->generic = normalizeForSearch(app->genericName);
            entry->id = normalizeForSearch(app->id);
            entry->comment = normalizeForSearch(app->comment);
            for (const std::string& k : app->keywords) entry->keywords.push_back(normalizeForSearch(k));
            const std::string lowerId = toLowerAscii(app->id);
            for (const AliasEntry& alias : aliasTable()) {
                // "code" must not match "code-something-else.app"
                if (!lowerId.starts_with(alias.id)) continue;
                const char next = lowerId.size() > alias.id.size() ? lowerId[alias.id.size()] : '\0';
                if (next != '\0' && next != '-' && next != '_') continue;
                for (const std::string_view n : alias.names) entry->aliases.push_back(normalizeForSearch(n));
            }
            entry->app = std::move(*app);
            found.push_back(std::move(entry));
        }
    }
    all_ = std::move(found);
    visible_.clear();
    for (const auto& entry : all_)
        if (!entry->app.noDisplay) visible_.push_back(&entry->app);
    std::sort(visible_.begin(), visible_.end(), [](const DesktopApp* a, const DesktopApp* b) {
        return a->name != b->name ? nameLess(a->name, b->name) : a->id < b->id;
    });
    icons_.reload();
}

const DesktopApp* DesktopAppsService::byId(std::string_view id) const {
    if (id.ends_with(".desktop")) id.remove_suffix(8);
    for (const auto& entry : all_)
        if (entry->app.id == id) return &entry->app;
    return nullptr;
}

const DesktopApp* DesktopAppsService::forWindowClass(std::string_view appClass) const {
    if (appClass.empty()) return nullptr;
    const std::string wanted = toLowerAscii(appClass);
    const DesktopApp* best = nullptr;
    int bestRank = 0;
    for (const auto& entry : all_) {
        const DesktopApp& app = entry->app;
        const std::string id = toLowerAscii(app.id);
        const auto argv = app.command();
        const std::string program = argv.empty() ? "" : toLowerAscii(fs::path(argv[0]).filename().string());
        int rank = 0;
        if (app.id == appClass) rank = 6;
        else if (toLowerAscii(app.startupWmClass) == wanted) rank = 5;
        else if (id == wanted) rank = 4;
        else if (id.substr(id.rfind('.') + 1) == wanted) rank = 3;
        else if (wanted.substr(wanted.rfind('.') + 1) == id) rank = 2;
        else if (program == wanted) rank = 1;
        // An entry that is hidden may stand for a visible one
        const int full = rank == 0 ? 0 : rank * 2 + (app.noDisplay ? 0 : 1);
        if (full > bestRank) {
            best = &app;
            bestRank = full;
        }
    }
    return best;
}

int DesktopAppsService::score(const Indexed& app, const std::vector<TokenMatcher>& tokens) const {
    int total = 0;
    for (const TokenMatcher& m : tokens) {
        const auto weigh = [](int quality, int base) { return quality ? base + quality * 100 : 0; };
        int inKeywords = 0;
        for (const auto& k : app.keywords) inKeywords = std::max(inKeywords, m.quality(k));
        for (const auto& k : app.aliases) inKeywords = std::max(inKeywords, m.quality(k));
        int s = std::max({weigh(std::max(m.quality(app.name), m.quality(app.plainName)), 300),
                          weigh(inKeywords, 30), weigh(m.quality(app.generic), 20), weigh(m.quality(app.id), 10),
                          m.quality(app.comment) * 20});
        if (s == 0) {
            // Below every real match
            bool loose = m.fuzzy(app.name) || m.fuzzy(app.plainName);
            for (const auto& k : app.aliases) loose = loose || m.fuzzy(k);
            if (loose) s = 12;
        }
        if (s == 0) return 0;
        total += s;
    }
    return total;
}

std::vector<AppMatch> DesktopAppsService::search(std::string_view query, size_t limit) const {
    const std::vector<TokenMatcher> tokens = searchTokens(query);
    std::vector<AppMatch> out;
    if (tokens.empty()) return out;
    for (const auto& entry : all_) {
        if (entry->app.noDisplay) continue;
        if (const int s = score(*entry, tokens)) out.push_back({&entry->app, s});
    }
    std::sort(out.begin(), out.end(), [this](const AppMatch& a, const AppMatch& b) {
        if (a.score != b.score) return a.score > b.score;
        const double usedA = usageScore(a.app->id), usedB = usageScore(b.app->id);
        if (usedA != usedB) return usedA > usedB;
        return a.app->name != b.app->name ? nameLess(a.app->name, b.app->name) : a.app->id < b.app->id;
    });
    if (limit && out.size() > limit) out.resize(limit);
    return out;
}

std::vector<AppCategory> DesktopAppsService::categories() const {
    static const std::vector<std::tuple<const char*, const char*, std::set<std::string>>> tabs{
        {"internet", "인터넷", {"Network", "WebBrowser", "Email", "Chat", "InstantMessaging"}},
        {"dev", "개발", {"Development", "IDE", "TerminalEmulator"}},
        {"utility", "도구", {"Utility", "Office", "FileManager", "TextEditor", "Accessories"}},
        {"media", "미디어", {"AudioVideo", "Audio", "Video", "Graphics", "Game"}},
        {"system", "시스템", {"System", "Settings"}},
    };
    std::vector<AppCategory> out{{"all", "전체", visible_}};
    for (const auto& [id, label, tags] : tabs) {
        AppCategory category{id, label, {}};
        for (const DesktopApp* app : visible_)
            if (std::any_of(app->categories.begin(), app->categories.end(),
                            [&tags](const std::string& c) { return tags.contains(c); }))
                category.apps.push_back(app);
        if (!category.apps.empty()) out.push_back(std::move(category));
    }
    return out;
}

// Keeps the larger count per app, so launches made by both writers survive
void DesktopAppsService::loadHistory() {
    const auto text = readFile(options_.historyPath);
    const auto json = text ? Json::parse(trim(*text)) : std::nullopt;
    if (!json) return;
    for (const auto& [id, record] : (*json)["apps"].members()) {
        const auto n = int(record["n"].integer());
        const int64_t t = record["t"].integer();
        if (n <= 0 || t <= 0) continue;
        LaunchRecord& mine = history_[id];
        mine.count = std::max(mine.count, n);
        mine.lastMs = std::max(mine.lastMs, t);
    }
}

void DesktopAppsService::remember(const std::string& id) {
    if (id.empty()) return;
    loadHistory(); // the other writer may have been faster than inotify
    LaunchRecord& record = history_[id];
    record.count++;
    record.lastMs = nowMs();
    while (history_.size() > kHistoryMax)
        history_.erase(std::min_element(history_.begin(), history_.end(), [](const auto& a, const auto& b) {
            return a.second.lastMs < b.second.lastMs;
        }));
    if (options_.readOnly) return;
    Json entries = Json::object();
    for (const auto& [key, r] : history_) {
        Json entry = Json::object();
        entry.set("n", r.count).set("t", r.lastMs);
        entries.set(key, std::move(entry));
    }
    Json root = Json::object();
    root.set("version", 1).set("apps", std::move(entries));
    writeFileAtomic(options_.historyPath, root.dump() + "\n");
}

double DesktopAppsService::usageScore(const std::string& id) const {
    const auto it = history_.find(id);
    if (it == history_.end()) return 0;
    const double days = double(nowMs() - it->second.lastMs) / 86400000.0;
    return it->second.count * (days < 1 ? 4 : days < 7 ? 2 : days < 30 ? 1 : 0.4);
}

std::vector<const DesktopApp*> DesktopAppsService::recent(size_t limit) const {
    std::vector<std::pair<int64_t, const DesktopApp*>> found;
    for (const DesktopApp* app : visible_)
        if (const auto it = history_.find(app->id); it != history_.end()) found.emplace_back(it->second.lastMs, app);
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<const DesktopApp*> out;
    for (const auto& [at, app] : found)
        if (out.size() < limit) out.push_back(app);
    return out;
}

void DesktopAppsService::loadPinned() {
    pinnedIds_ = {"firefox", "org.kde.dolphin", "kitty", "com.t3tools.T3Code"};
    const auto text = readFile(options_.pinnedPath);
    const auto json = text ? Json::parse(trim(*text)) : std::nullopt;
    if (!json || !(*json)["pinned"].isArray()) return;
    hasPins_ = true;
    pinnedIds_.clear();
    for (const Json& id : (*json)["pinned"].items())
        if (id.isString()) pinnedIds_.push_back(id.string());
}

void DesktopAppsService::setPinnedIds(std::vector<std::string> ids) {
    pinnedIds_.clear();
    for (std::string& id : ids)
        if (!id.empty() && std::find(pinnedIds_.begin(), pinnedIds_.end(), id) == pinnedIds_.end())
            pinnedIds_.push_back(std::move(id));
    hasPins_ = true;
    if (options_.readOnly) return;
    Json list = Json::array();
    for (const std::string& id : pinnedIds_) list.push(id);
    Json root = Json::object();
    root.set("version", 1).set("pinned", std::move(list));
    writeFileAtomic(options_.pinnedPath, root.dump() + "\n");
}

void DesktopAppsService::pin(const std::string& id) {
    auto ids = pinnedIds_;
    ids.push_back(id);
    setPinnedIds(std::move(ids));
}

void DesktopAppsService::unpin(const std::string& id) {
    auto ids = pinnedIds_;
    std::erase(ids, id);
    setPinnedIds(std::move(ids));
}

std::vector<const DesktopApp*> DesktopAppsService::pinned(size_t limit) const {
    std::vector<const DesktopApp*> out;
    const auto add = [&](const DesktopApp* app) {
        if (app && !app->noDisplay && out.size() < limit && std::find(out.begin(), out.end(), app) == out.end())
            out.push_back(app);
    };
    const auto find = [this](std::string_view id) {
        const DesktopApp* app = byId(id);
        return app && !app->noDisplay ? app : forWindowClass(id);
    };
    for (const std::string& id : pinnedIds_) add(find(id));
    if (hasPins_) return out; // the user chose; nothing is added on top
    std::vector<const DesktopApp*> used;
    for (const DesktopApp* app : visible_)
        if (usageScore(app->id) > 0) used.push_back(app);
    std::stable_sort(used.begin(), used.end(),
                     [this](const auto* a, const auto* b) { return usageScore(a->id) > usageScore(b->id); });
    for (size_t i = 0; i < used.size() && i < 6; i++) add(used[i]);
    for (const char* id : {"org.gnome.TextEditor", "org.gnome.Calculator", "org.pulseaudio.pavucontrol",
                           "com.interversehq.qView", "org.gnome.Meld", "btop", "micro", "cachyos-hello", "cachyos-pi",
                           "btrfs-assistant", "nwg-look", "org.cachyos.KernelManager", "Alacritty", "vim"})
        add(byId(id));
    for (const DesktopApp* app : visible_) add(app);
    return out;
}

std::vector<std::string> DesktopAppsService::launchArgv(const DesktopApp& app) {
    const std::vector<std::string> command = app.command();
    if (command.empty()) return {};
    std::vector<std::string> argv{"uwsm", "app", "--"};
    if (app.terminal) argv.insert(argv.end(), {"kitty", "-e"});
    argv.insert(argv.end(), command.begin(), command.end());
    return argv;
}

bool DesktopAppsService::launch(const DesktopApp& app, LaunchMode mode) {
    const std::vector<std::string> argv = launchArgv(app);
    if (argv.empty()) return false;
    const std::string id = app.id;
    bool ok = mode != LaunchMode::Default && ruleLauncher && ruleLauncher(app, argv, mode);
    if (!ok) {
        ProcessOptions options;
        options.cwd = app.workingDirectory;
        ok = processes_.detach(argv, options);
    }
    if (ok) remember(id);
    return ok;
}

bool DesktopAppsService::launchAction(const DesktopApp& app, std::string_view actionId) {
    for (const DesktopAction& action : app.actions) {
        if (action.id != actionId) continue;
        DesktopApp copy = app;
        copy.exec = action.exec;
        return launch(copy);
    }
    return false;
}

ImagePtr DesktopAppsService::icon(const DesktopApp& app, int size, Alpha alpha) {
    return icons_.loadFirst({app.icon, app.id, app.startupWmClass, "application-x-executable"}, size, alpha);
}

} // namespace os_services
