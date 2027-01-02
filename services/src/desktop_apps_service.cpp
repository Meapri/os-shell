#include "os_services/desktop_apps_service.hpp"

#include "os_services/hangul.hpp"
#include "os_services/json.hpp"
#include "os_services/paths.hpp"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace os_services {
namespace {

namespace fs = std::filesystem;

constexpr size_t kHistoryMax = 80;

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Transparent string_view lookup for unordered_map<std::string, ...>
struct SvHash {
    using is_transparent = void;
    size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
    size_t operator()(const std::string& s) const noexcept { return std::hash<std::string_view>{}(s); }
};
struct SvEq {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept { return a == b; }
};

template <typename V>
using StringMap = std::unordered_map<std::string, V, SvHash, SvEq>;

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
inline int localeRank(std::string_view tag, std::string_view localeBase, std::string_view localeLang) {
    if (tag == localeBase) return 2;
    return tag == localeLang ? 1 : -1;
}

std::string unescape(std::string_view value) {
    if (value.find('\\') == value.npos) return std::string(value);
    std::string out;
    out.reserve(value.size());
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
    if (value.empty()) return out;
    if (value.find('\\') == value.npos) {
        // Fast path: no escapes
        while (!value.empty()) {
            const size_t semi = value.find(';');
            const std::string_view part = trim(value.substr(0, semi));
            if (!part.empty()) out.emplace_back(part);
            if (semi == value.npos) break;
            value.remove_prefix(semi + 1);
        }
        return out;
    }
    std::string item;
    for (size_t i = 0; i < value.size(); i++) {
        if (value[i] == '\\' && i + 1 < value.size() && value[i + 1] == ';') {
            item += ';';
            i++;
        } else if (value[i] == ';') {
            if (const std::string_view t = trim(item); !t.empty()) out.push_back(unescape(t));
            item.clear();
        } else {
            item += value[i];
        }
    }
    if (const std::string_view t = trim(item); !t.empty()) out.push_back(unescape(t));
    return out;
}

bool inPath(std::string_view program) {
    if (program.find('/') != program.npos) {
        std::string p(program);
        return access(p.c_str(), X_OK) == 0;
    }
    const char* rawPath = std::getenv("PATH");
    std::string_view pathEnv = (rawPath && *rawPath) ? std::string_view(rawPath) : std::string_view("/usr/bin");
    std::string probe;
    while (true) {
        const size_t colon = pathEnv.find(':');
        const std::string_view dir = pathEnv.substr(0, colon);
        probe.clear();
        probe.reserve(dir.size() + 1 + program.size());
        probe.append(dir);
        probe.push_back('/');
        probe.append(program);
        if (access(probe.c_str(), X_OK) == 0) return true;
        if (colon == pathEnv.npos) break;
        pathEnv.remove_prefix(colon + 1);
    }
    return false;
}

struct RankedView {
    int rank = -1;
    std::string_view value;
    void set(int r, std::string_view v) {
        if (r > rank) {
            rank = r;
            value = v;
        }
    }
    bool flag() const { return rank >= 0 && (value == "true" || value == "1"); }
};

struct RawAction {
    std::string_view id;
    RankedView name, icon, exec;
};

} // namespace

struct DesktopAppsService::Indexed {
    DesktopApp app;
    std::u32string name, plainName, generic, id, comment;
    std::vector<std::u32string> keywords, aliases;
    size_t sortRank = 0;
    bool samePlainName = false;
    bool hangulName = false;

    // Per-instance O(1) lookup indices kept out of the public header to preserve ABI compatibility.
    struct FastIndex {
        std::vector<const Indexed*> visibleIndexed;
        bool lookupsBuilt = false;
        StringMap<const DesktopApp*> byId;
        // Disjoint priority tiers for forWindowClass(): rank 5 -> 4/2 -> 3 -> 1 (rank 6 uses byId)
        StringMap<const DesktopApp*> byLowerWmClass;
        StringMap<const DesktopApp*> byLowerId;
        StringMap<const DesktopApp*> byLowerIdTail;
        StringMap<const DesktopApp*> byLowerProgram;

        static void insertTier(StringMap<const DesktopApp*>& map, std::string key, const DesktopApp* app) {
            if (key.empty()) return;
            auto [it, inserted] = map.try_emplace(std::move(key), app);
            if (!inserted && it->second->noDisplay && !app->noDisplay) it->second = app;
        }

        void ensureLookups(const std::vector<std::unique_ptr<Indexed>>& all) {
            if (lookupsBuilt) return;
            lookupsBuilt = true;
            byId.reserve(all.size());
            byLowerId.reserve(all.size());
            byLowerIdTail.reserve(all.size());
            byLowerWmClass.reserve(all.size());
            byLowerProgram.reserve(all.size());
            for (const auto& entry : all) {
                const DesktopApp* app = &entry->app;
                byId.emplace(app->id, app);
                if (!app->startupWmClass.empty()) insertTier(byLowerWmClass, toLowerAscii(app->startupWmClass), app);
                std::string lowerId = toLowerAscii(app->id);
                const size_t dot = lowerId.rfind('.');
                std::string lowerTail = dot == lowerId.npos ? lowerId : lowerId.substr(dot + 1);
                insertTier(byLowerId, std::move(lowerId), app);
                insertTier(byLowerIdTail, std::move(lowerTail), app);
                if (!app->exec.empty()) {
                    const auto argv = app->command();
                    if (!argv.empty() && !argv[0].empty()) {
                        const size_t slash = argv[0].rfind('/');
                        const std::string_view base = slash == argv[0].npos
                            ? std::string_view(argv[0])
                            : std::string_view(argv[0]).substr(slash + 1);
                        if (!base.empty()) insertTier(byLowerProgram, toLowerAscii(base), app);
                    }
                }
            }
        }
    };
};

namespace {

using FastIndex = void; // accessed via Indexed::FastIndex inside member functions

std::mutex gIndexMutex;
std::unordered_map<const DesktopAppsService*, std::shared_ptr<void>> gFastIndices;

template <typename T>
std::shared_ptr<T> getFastIndex(const DesktopAppsService* self) {
    const std::lock_guard lock(gIndexMutex);
    const auto it = gFastIndices.find(self);
    return it == gFastIndices.end() ? nullptr : std::static_pointer_cast<T>(it->second);
}

void setFastIndex(const DesktopAppsService* self, std::shared_ptr<void> idx) {
    const std::lock_guard lock(gIndexMutex);
    gFastIndices[self] = std::move(idx);
}

void dropFastIndex(const DesktopAppsService* self) {
    const std::lock_guard lock(gIndexMutex);
    gFastIndices.erase(self);
}

bool desktopListedIn(std::string_view rawList, std::string_view currentDesktop) {
    if (rawList.empty() || currentDesktop.empty()) return false;
    for (const std::string& d : list(rawList)) {
        std::string_view env = currentDesktop;
        while (true) {
            const size_t colon = env.find(':');
            if (env.substr(0, colon) == d) return true;
            if (colon == env.npos) break;
            env.remove_prefix(colon + 1);
        }
    }
    return false;
}

} // namespace

std::vector<std::string> DesktopApp::command() const {
    return DesktopAppsService::parseExec(exec, this);
}

std::optional<DesktopApp> DesktopAppsService::parse(std::string_view text, std::string id, std::string_view locale) {
    const std::string_view localeBase = locale.substr(0, locale.find_first_of(".@"));
    const std::string_view localeLang = localeBase.substr(0, localeBase.find('_'));

    enum class SecKind { None, Entry, Action } secKind = SecKind::None;
    bool hasEntry = false;

    RankedView type, name, genericName, comment, exec, icon, startupWmClass, workingDirectory;
    RankedView categories, keywords, terminal, noDisplay, hidden, onlyShowIn, notShowIn, tryExec, actionsList;
    std::string_view unlocalizedName;
    bool hasUnlocalizedName = false;
    std::vector<RawAction> rawActions;
    RawAction* currentAction = nullptr;

    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            const size_t close = line.find(']');
            const std::string_view sec = close == line.npos ? line.substr(1) : line.substr(1, close - 1);
            if (sec == "Desktop Entry") {
                secKind = SecKind::Entry;
                hasEntry = true;
                currentAction = nullptr;
            } else if (sec.starts_with("Desktop Action ")) {
                secKind = SecKind::Action;
                const std::string_view actionId = sec.substr(15);
                currentAction = nullptr;
                for (RawAction& a : rawActions) {
                    if (a.id == actionId) {
                        currentAction = &a;
                        break;
                    }
                }
                if (!currentAction) {
                    rawActions.push_back(RawAction{actionId, {}, {}, {}});
                    currentAction = &rawActions.back();
                }
            } else {
                secKind = SecKind::None;
                currentAction = nullptr;
            }
            continue;
        }
        if (secKind == SecKind::None) continue;
        const size_t eq = line.find('=');
        if (eq == line.npos) continue;
        std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));
        int rank = 0;
        if (const size_t bracket = key.find('['); bracket != key.npos && key.back() == ']') {
            rank = localeRank(key.substr(bracket + 1, key.size() - bracket - 2), localeBase, localeLang);
            if (rank < 0) continue;
            key = key.substr(0, bracket);
        }

        if (secKind == SecKind::Entry) {
            if (key == "Name") {
                if (rank == 0 && !hasUnlocalizedName) {
                    unlocalizedName = value;
                    hasUnlocalizedName = true;
                }
                name.set(rank, value);
            } else if (key == "Exec") {
                exec.set(rank, value);
            } else if (key == "Icon") {
                icon.set(rank, value);
            } else if (key == "Type") {
                type.set(rank, value);
            } else if (key == "NoDisplay") {
                noDisplay.set(rank, value);
            } else if (key == "Hidden") {
                hidden.set(rank, value);
            } else if (key == "GenericName") {
                genericName.set(rank, value);
            } else if (key == "Comment") {
                comment.set(rank, value);
            } else if (key == "Categories") {
                categories.set(rank, value);
            } else if (key == "Keywords") {
                keywords.set(rank, value);
            } else if (key == "StartupWMClass") {
                startupWmClass.set(rank, value);
            } else if (key == "Path") {
                workingDirectory.set(rank, value);
            } else if (key == "Terminal") {
                terminal.set(rank, value);
            } else if (key == "OnlyShowIn") {
                onlyShowIn.set(rank, value);
            } else if (key == "NotShowIn") {
                notShowIn.set(rank, value);
            } else if (key == "TryExec") {
                tryExec.set(rank, value);
            } else if (key == "Actions") {
                actionsList.set(rank, value);
            }
        } else if (currentAction) {
            if (key == "Name") currentAction->name.set(rank, value);
            else if (key == "Icon") currentAction->icon.set(rank, value);
            else if (key == "Exec") currentAction->exec.set(rank, value);
        }
    }

    if (!hasEntry) return {};
    if (type.rank >= 0 && !type.value.empty() && type.value != "Application") return {};
    if (name.rank < 0 || name.value.empty()) return {};

    DesktopApp app;
    app.id = std::move(id);
    app.name = unescape(name.value);
    if (app.name.empty()) return {};
    if (hasUnlocalizedName) app.unlocalizedName = unescape(unlocalizedName);
    if (genericName.rank >= 0) app.genericName = unescape(genericName.value);
    if (comment.rank >= 0) app.comment = unescape(comment.value);
    if (exec.rank >= 0) app.exec = unescape(exec.value);
    if (icon.rank >= 0) app.icon = unescape(icon.value);
    if (startupWmClass.rank >= 0) app.startupWmClass = unescape(startupWmClass.value);
    if (workingDirectory.rank >= 0) app.workingDirectory = unescape(workingDirectory.value);
    if (categories.rank >= 0) app.categories = list(categories.value);
    if (keywords.rank >= 0) app.keywords = list(keywords.value);
    app.terminal = terminal.flag();
    app.noDisplay = noDisplay.flag() || hidden.flag();

    if (!app.noDisplay && ((onlyShowIn.rank >= 0 && !onlyShowIn.value.empty())
                           || (notShowIn.rank >= 0 && !notShowIn.value.empty()))) {
        const char* cur = std::getenv("XDG_CURRENT_DESKTOP");
        const std::string_view currentDesktop = cur ? std::string_view(cur) : std::string_view{};
        if (onlyShowIn.rank >= 0 && !onlyShowIn.value.empty() && !desktopListedIn(onlyShowIn.value, currentDesktop))
            app.noDisplay = true;
        if (!app.noDisplay && notShowIn.rank >= 0 && !notShowIn.value.empty()
            && desktopListedIn(notShowIn.value, currentDesktop))
            app.noDisplay = true;
    }
    if (!app.noDisplay && tryExec.rank >= 0 && !tryExec.value.empty()) {
        const std::string program = unescape(tryExec.value);
        if (!program.empty() && !inPath(program)) app.noDisplay = true;
    }

    if (actionsList.rank >= 0 && !actionsList.value.empty() && !rawActions.empty()) {
        for (const std::string& action : list(actionsList.value)) {
            for (const RawAction& ra : rawActions) {
                if (ra.id != action) continue;
                if (ra.exec.rank < 0 || ra.exec.value.empty()) break;
                app.actions.push_back({action, ra.name.rank >= 0 ? unescape(ra.name.value) : "",
                                       ra.icon.rank >= 0 ? unescape(ra.icon.value) : "", unescape(ra.exec.value)});
                break;
            }
        }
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

DesktopAppsService::~DesktopAppsService() {
    dropFastIndex(this);
}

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
    std::unordered_set<std::string> seen;
    seen.reserve(128);
    for (const std::string& root : options_.applicationDirs) {
        std::error_code ec;
        std::string_view rootView(root);
        while (rootView.size() > 1 && rootView.back() == '/') rootView.remove_suffix(1);
        const size_t prefixLen = rootView.size() + 1;
        fs::recursive_directory_iterator it(root, fs::directory_options::follow_directory_symlink
                                                      | fs::directory_options::skip_permission_denied, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > 4) {
                it.disable_recursion_pending();
                continue;
            }
            const std::string& fullPath = it->path().native();
            if (!fullPath.ends_with(".desktop") || fullPath.size() <= prefixLen + 8) continue;
            std::string id(fullPath.data() + prefixLen, fullPath.size() - prefixLen - 8);
            std::replace(id.begin(), id.end(), '/', '-');
            if (seen.contains(id)) continue; // the user's own copy wins, also to hide an app
            const auto text = readFile(fullPath);
            if (!text) continue;
            auto app = parse(*text, id, options_.locale);
            seen.insert(std::move(id));
            if (!app) continue;
            app->path = fullPath;
            auto entry = std::make_unique<Indexed>();
            // Skip search/초성 indexing for NoDisplay=true apps (still indexed for byId/forWindowClass)
            if (!app->noDisplay) {
                entry->name = normalizeForSearch(app->name);
                entry->hangulName = !entry->name.empty() && choseongOf(entry->name[0]) != 0;
                if (app->unlocalizedName == app->name) {
                    entry->samePlainName = true;
                } else {
                    entry->plainName = normalizeForSearch(app->unlocalizedName);
                    entry->samePlainName = (entry->plainName == entry->name);
                    if (entry->samePlainName) entry->plainName.clear();
                }
                entry->generic = normalizeForSearch(app->genericName);
                entry->id = normalizeForSearch(app->id);
                entry->comment = normalizeForSearch(app->comment);
                entry->keywords.reserve(app->keywords.size());
                for (const std::string& k : app->keywords) entry->keywords.push_back(normalizeForSearch(k));
                const std::string lowerId = toLowerAscii(app->id);
                for (const AliasEntry& alias : aliasTable()) {
                    // "code" must not match "code-something-else.app"
                    if (!lowerId.starts_with(alias.id)) continue;
                    const char next = lowerId.size() > alias.id.size() ? lowerId[alias.id.size()] : '\0';
                    if (next != '\0' && next != '-' && next != '_') continue;
                    for (const std::string_view n : alias.names) entry->aliases.push_back(normalizeForSearch(n));
                }
            }
            entry->app = std::move(*app);
            found.push_back(std::move(entry));
        }
    }
    all_ = std::move(found);

    auto fast = std::make_shared<Indexed::FastIndex>();
    std::vector<Indexed*> vis;
    vis.reserve(all_.size());
    for (const auto& entry : all_)
        if (!entry->app.noDisplay) vis.push_back(entry.get());

    std::sort(vis.begin(), vis.end(), [](const Indexed* a, const Indexed* b) {
        if (a->app.name != b->app.name) {
            if (a->hangulName != b->hangulName) return a->hangulName;
            return a->name != b->name ? a->name < b->name : a->app.name < b->app.name;
        }
        return a->app.id < b->app.id;
    });

    visible_.clear();
    visible_.reserve(vis.size());
    fast->visibleIndexed.reserve(vis.size());
    for (size_t i = 0; i < vis.size(); ++i) {
        vis[i]->sortRank = i;
        visible_.push_back(&vis[i]->app);
        fast->visibleIndexed.push_back(vis[i]);
    }
    setFastIndex(this, std::move(fast));
    icons_.reload();
}

const DesktopApp* DesktopAppsService::byId(std::string_view id) const {
    if (id.ends_with(".desktop")) id.remove_suffix(8);
    if (const auto fast = getFastIndex<Indexed::FastIndex>(this)) {
        fast->ensureLookups(all_);
        const auto it = fast->byId.find(id);
        return it == fast->byId.end() ? nullptr : it->second;
    }
    for (const auto& entry : all_)
        if (entry->app.id == id) return &entry->app;
    return nullptr;
}

const DesktopApp* DesktopAppsService::forWindowClass(std::string_view appClass) const {
    if (appClass.empty()) return nullptr;
    const auto fast = getFastIndex<Indexed::FastIndex>(this);
    if (!fast) return nullptr;
    fast->ensureLookups(all_);
    // Prefer visible (!noDisplay) apps across all ranks so hidden URL-handler .desktop files
    // (e.g. com.t3tools.T3Code.desktop) never shadow the real app matching via StartupWMClass.
    const DesktopApp* hiddenFallback = nullptr;
    const auto pick = [&](const DesktopApp* app) -> const DesktopApp* {
        if (!app) return nullptr;
        if (!app->noDisplay) return app;
        if (!hiddenFallback) hiddenFallback = app;
        return nullptr;
    };
    // Rank 6: exact app.id == appClass
    if (const auto it = fast->byId.find(appClass); it != fast->byId.end()) {
        if (const auto* vis = pick(it->second)) return vis;
    }
    const std::string wanted = toLowerAscii(appClass);
    // Rank 5: lower(startupWmClass) == wanted
    if (const auto it = fast->byLowerWmClass.find(wanted); it != fast->byLowerWmClass.end()) {
        if (const auto* vis = pick(it->second)) return vis;
    }
    // Rank 4: lower(id) == wanted
    if (const auto it = fast->byLowerId.find(wanted); it != fast->byLowerId.end()) {
        if (const auto* vis = pick(it->second)) return vis;
    }
    // Rank 3: tail(lower(id)) == wanted
    if (const auto it = fast->byLowerIdTail.find(wanted); it != fast->byLowerIdTail.end()) {
        if (const auto* vis = pick(it->second)) return vis;
    }
    // Rank 2: lower(id) == tail(wanted)
    const size_t dot = wanted.rfind('.');
    if (dot != wanted.npos) {
        const std::string_view tail = std::string_view(wanted).substr(dot + 1);
        if (const auto it = fast->byLowerId.find(tail); it != fast->byLowerId.end()) {
            if (const auto* vis = pick(it->second)) return vis;
        }
    }
    // Rank 1: lower(program) == wanted
    if (const auto it = fast->byLowerProgram.find(wanted); it != fast->byLowerProgram.end()) {
        if (const auto* vis = pick(it->second)) return vis;
    }
    return hiddenFallback;
}

int DesktopAppsService::score(const Indexed& app, const std::vector<TokenMatcher>& tokens) const {
    int total = 0;
    for (const TokenMatcher& m : tokens) {
        // Name / plainName weight: quality ? 300 + quality * 100 : 0 (400..600)
        // Strictly exceeds max of keywords/aliases (330), generic (320), id (310), comment (60).
        int nameQ = m.quality(app.name);
        if (nameQ < 3 && !app.samePlainName) nameQ = std::max(nameQ, m.quality(app.plainName));
        int s = 0;
        if (nameQ > 0) {
            s = 300 + nameQ * 100;
        } else {
            int inKeywords = 0;
            for (const auto& k : app.keywords) {
                inKeywords = std::max(inKeywords, m.quality(k));
                if (inKeywords == 3) break;
            }
            if (inKeywords < 3) {
                for (const auto& k : app.aliases) {
                    inKeywords = std::max(inKeywords, m.quality(k));
                    if (inKeywords == 3) break;
                }
            }
            s = inKeywords ? 30 + inKeywords * 100 : 0;
            if (inKeywords < 3) {
                const int genQ = m.quality(app.generic);
                if (genQ) s = std::max(s, 20 + genQ * 100);
                if (genQ < 3) {
                    const int idQ = m.quality(app.id);
                    if (idQ) s = std::max(s, 10 + idQ * 100);
                }
            }
            if (s == 0) {
                const int comQ = m.quality(app.comment);
                if (comQ) {
                    s = comQ * 20;
                } else {
                    bool loose = m.fuzzy(app.name) || (!app.samePlainName && m.fuzzy(app.plainName));
                    if (!loose) {
                        for (const auto& k : app.aliases) {
                            if (m.fuzzy(k)) {
                                loose = true;
                                break;
                            }
                        }
                    }
                    if (loose) s = 12;
                }
            }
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
    const auto fast = getFastIndex<Indexed::FastIndex>(this);
    if (!fast) return out;

    struct RankedMatch {
        const DesktopApp* app;
        int score;
        double usage;
        size_t sortRank;
    };
    std::vector<RankedMatch> matched;
    const bool hasHistory = !history_.empty();
    const int64_t now = hasHistory ? nowMs() : 0;

    for (const Indexed* entry : fast->visibleIndexed) {
        if (const int s = score(*entry, tokens)) {
            double used = 0;
            if (hasHistory) {
                if (const auto it = history_.find(entry->app.id); it != history_.end()) {
                    const double days = double(now - it->second.lastMs) / 86400000.0;
                    used = it->second.count * (days < 1 ? 4 : days < 7 ? 2 : days < 30 ? 1 : 0.4);
                }
            }
            matched.push_back({&entry->app, s, used, entry->sortRank});
        }
    }

    const auto cmp = [](const RankedMatch& a, const RankedMatch& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.usage != b.usage) return a.usage > b.usage;
        return a.sortRank < b.sortRank;
    };
    if (limit && limit < matched.size()) {
        std::partial_sort(matched.begin(), matched.begin() + ptrdiff_t(limit), matched.end(), cmp);
        matched.resize(limit);
    } else {
        std::sort(matched.begin(), matched.end(), cmp);
    }
    out.reserve(matched.size());
    for (const RankedMatch& m : matched) out.push_back({m.app, m.score});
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
