// System tray: org.kde.StatusNotifierWatcher, a StatusNotifierItem client and com.canonical.dbusmenu.
#pragma once

#include "os_services/bus.hpp"
#include "os_services/icon_resolver.hpp"
#include "os_services/reactor.hpp"
#include "os_services/service.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace os_services {

struct TrayItem {
    std::string key;     // identifies the item in every call below: bus name + object path
    std::string busName; // unique name of the application
    std::string path;
    std::string id, title, category;
    std::string status; // "Active", "Passive" (hide it) or "NeedsAttention"
    std::string iconName, attentionIconName, overlayIconName, iconThemePath;
    std::vector<ImagePtr> iconPixmaps, attentionPixmaps, overlayPixmaps; // straight alpha
    std::string tooltipTitle, tooltipText;
    std::string menuPath;    // empty: the app has no D-Bus menu
    bool itemIsMenu = false; // a left click should open the menu
};

struct MenuItem {
    int id = 0;
    std::string label; // without mnemonic underscores
    std::string iconName;
    ImagePtr icon;
    bool enabled = true, visible = true, separator = false, submenu = false;
    enum class Toggle { None, Check, Radio } toggle = Toggle::None;
    bool checked = false;
    std::vector<MenuItem> children;
};

class SniTrayService final : public Service {
public:
    // ActiveShell: is the watcher, or waits in the bus queue behind the running one and shows that
    // one's items meanwhile. ReadOnly: only looks at an existing watcher and registers nothing.
    explicit SniTrayService(BusRole role = BusRole::ReadOnly);
    ~SniTrayService() override;

    const char* name() const override { return "sni-tray"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    bool start();
    bool isWatcher() const { return isWatcher_; }

    Signal<> changed;                          // an item came, went or updated
    Signal<const std::string&> menuChanged;    // key; fetch the menu again if it is open

    std::vector<const TrayItem*> items() const; // in the order they registered
    const TrayItem* item(const std::string& key) const;
    // The icon for the current status, from pixmaps or the icon theme
    ImagePtr icon(const std::string& key, int size, IconResolver& icons, Alpha alpha = Alpha::Premultiplied) const;

    // Screen coordinates let an app place its own window. `needsMenu` runs when the app has no
    // click action and its menu should open instead.
    void activate(const std::string& key, int x, int y, std::function<void()> needsMenu = {});
    void secondaryActivate(const std::string& key, int x, int y);
    void contextMenu(const std::string& key, int x, int y); // for items without a menuPath
    void scroll(const std::string& key, int delta, bool horizontal = false);
    // Lets the app raise its window under Wayland; call right before activate()
    void provideActivationToken(const std::string& key, const std::string& token);

    using MenuReply = std::function<void(bool ok, const MenuItem& root)>;
    // The whole tree, after giving the app a chance to fill it (AboutToShow). `parent` 0 is the root.
    void fetchMenu(const std::string& key, MenuReply reply, int parent = 0);
    void clickMenuItem(const std::string& key, int menuId);
    void menuOpened(const std::string& key, int menuId = 0);
    void menuClosed(const std::string& key, int menuId = 0);

private:
    struct Entry;
    static const sd_bus_vtable kWatcherVtable[];
    static int onRegisterItem(sd_bus_message* m, void* self, sd_bus_error*);
    static int onRegisterHost(sd_bus_message* m, void* self, sd_bus_error*);
    static int onGetItems(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void* self, sd_bus_error*);
    static int onGetHostRegistered(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void* self, sd_bus_error*);
    static int onGetVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void* self, sd_bus_error*);

    void becomeWatcher();
    void followForeignWatcher();
    void addItem(const std::string& service, const std::string& path, const std::string& announced);
    void removeItem(const std::string& key);
    void refreshItem(const std::string& key);
    void refreshSoon(const std::string& key);
    void readItem(Entry& entry, sd_bus_message* m);
    void onItemSignal(sd_bus_message* m);
    void onMenuSignal(sd_bus_message* m);
    void menuEvent(const std::string& key, int menuId, const char* type);
    void emitWatcherSignal(const char* member, const std::string& value);
    Entry* find(const std::string& key) const;

    BusRole role_;
    Reactor reactor_;
    Bus bus_{reactor_};
    bool isWatcher_ = false;
    std::vector<std::unique_ptr<Entry>> entries_;
};

} // namespace os_services
