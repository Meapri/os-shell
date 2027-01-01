#include "os_services/sni_tray_service.hpp"

#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace os_services {
namespace {

constexpr const char* kWatcher = "org.kde.StatusNotifierWatcher";
constexpr const char* kWatcherPath = "/StatusNotifierWatcher";
constexpr const char* kItem = "org.kde.StatusNotifierItem";
constexpr const char* kMenu = "com.canonical.dbusmenu";
constexpr const char* kProperties = "org.freedesktop.DBus.Properties";
constexpr int kPixmapMax = 1024;
constexpr int kMenuDepthMax = 32;

// "Name" + "/path" as watchers announce items: "org.app-1-1/StatusNotifierItem", ":1.42" or
// ":1.42/org/ayatana/…"
std::pair<std::string, std::string> splitService(const std::string& service) {
    const size_t slash = service.find('/');
    if (slash == service.npos) return {service, "/StatusNotifierItem"};
    return {service.substr(0, slash), service.substr(slash)};
}

// a(iiay): ARGB32 in network byte order
std::vector<ImagePtr> readPixmaps(sd_bus_message* m) {
    std::vector<ImagePtr> out;
    const char* contents = nullptr;
    char type = 0;
    if (sd_bus_message_peek_type(m, &type, &contents) <= 0) return out;
    if (type != 'v' || !contents || std::strcmp(contents, "a(iiay)") != 0) {
        sd_bus_message_skip(m, "v");
        return out;
    }
    sd_bus_message_enter_container(m, 'v', "a(iiay)");
    sd_bus_message_enter_container(m, 'a', "(iiay)");
    while (sd_bus_message_enter_container(m, 'r', "iiay") > 0) {
        int32_t width = 0, height = 0;
        const void* data = nullptr;
        size_t size = 0;
        sd_bus_message_read(m, "ii", &width, &height);
        sd_bus_message_read_array(m, 'y', &data, &size);
        sd_bus_message_exit_container(m);
        if (width <= 0 || height <= 0 || width > kPixmapMax || height > kPixmapMax
            || size < size_t(width) * size_t(height) * 4)
            continue;
        auto image = std::make_shared<RgbaImage>();
        image->width = width;
        image->height = height;
        image->premultiplied = false;
        image->pixels.resize(size_t(width) * size_t(height) * 4);
        const auto* in = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < image->pixels.size(); i += 4) {
            image->pixels[i] = in[i + 1];
            image->pixels[i + 1] = in[i + 2];
            image->pixels[i + 2] = in[i + 3];
            image->pixels[i + 3] = in[i];
        }
        out.push_back(std::move(image));
    }
    sd_bus_message_exit_container(m);
    sd_bus_message_exit_container(m);
    return out;
}

// "_File" -> "File", "a__b" -> "a_b"
std::string withoutMnemonic(const std::string& label) {
    std::string out;
    for (size_t i = 0; i < label.size(); i++) {
        if (label[i] == '_') {
            if (i + 1 < label.size() && label[i + 1] == '_') out += label[i++];
            continue;
        }
        out += label[i];
    }
    return out;
}

// (ia{sv}av)
bool readMenuNode(sd_bus_message* m, MenuItem& out, int depth) {
    if (depth > kMenuDepthMax || sd_bus_message_enter_container(m, 'r', "ia{sv}av") <= 0) return false;
    sd_bus_message_read(m, "i", &out.id);
    const bool ok = readProperties(m, [&out](const std::string& key, sd_bus_message* v) {
        if (key == "label") out.label = withoutMnemonic(variantString(v));
        else if (key == "type") out.separator = variantString(v) == "separator";
        else if (key == "enabled") out.enabled = variantBool(v, true);
        else if (key == "visible") out.visible = variantBool(v, true);
        else if (key == "icon-name") out.iconName = variantString(v);
        else if (key == "children-display") out.submenu = variantString(v) == "submenu";
        else if (key == "toggle-state") out.checked = variantInteger(v) == 1;
        else if (key == "toggle-type") {
            const std::string type = variantString(v);
            out.toggle = type == "checkmark" ? MenuItem::Toggle::Check
                : type == "radio"            ? MenuItem::Toggle::Radio
                                             : MenuItem::Toggle::None;
        } else if (key == "icon-data") {
            const char* contents = nullptr;
            char type = 0;
            sd_bus_message_peek_type(v, &type, &contents);
            if (!contents || std::strcmp(contents, "ay") != 0) {
                sd_bus_message_skip(v, "v");
                return;
            }
            const void* data = nullptr;
            size_t size = 0;
            sd_bus_message_enter_container(v, 'v', "ay");
            sd_bus_message_read_array(v, 'y', &data, &size);
            sd_bus_message_exit_container(v);
            if (data) out.icon = IconResolver::rasterizeData({static_cast<const char*>(data), size}, 32);
        } else {
            sd_bus_message_skip(v, "v");
        }
    });
    if (!ok || sd_bus_message_enter_container(m, 'a', "v") <= 0) return false;
    while (sd_bus_message_enter_container(m, 'v', "(ia{sv}av)") > 0) {
        MenuItem child;
        if (!readMenuNode(m, child, depth + 1)) return false;
        out.children.push_back(std::move(child));
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    return sd_bus_message_exit_container(m) >= 0;
}

bool samePixmaps(const std::vector<ImagePtr>& a, const std::vector<ImagePtr>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i]) continue;
        if (!a[i] || !b[i] || a[i]->width != b[i]->width || a[i]->height != b[i]->height
            || a[i]->premultiplied != b[i]->premultiplied || a[i]->pixels != b[i]->pixels)
            return false;
    }
    return true;
}

bool sameTrayItem(const TrayItem& a, const TrayItem& b) {
    return a.key == b.key && a.busName == b.busName && a.path == b.path && a.id == b.id && a.title == b.title
        && a.category == b.category && a.status == b.status && a.iconName == b.iconName
        && a.attentionIconName == b.attentionIconName && a.overlayIconName == b.overlayIconName
        && a.iconThemePath == b.iconThemePath && a.tooltipTitle == b.tooltipTitle && a.tooltipText == b.tooltipText
        && a.menuPath == b.menuPath && a.itemIsMenu == b.itemIsMenu && samePixmaps(a.iconPixmaps, b.iconPixmaps)
        && samePixmaps(a.attentionPixmaps, b.attentionPixmaps) && samePixmaps(a.overlayPixmaps, b.overlayPixmaps);
}

} // namespace

struct SniTrayService::Entry {
    TrayItem item;
    std::string announced; // as it is listed in RegisteredStatusNotifierItems
    sd_bus_slot* ownerMatch = nullptr;
    Reactor::Id refreshTimer = 0;
    bool loaded = false; // shown once its properties have arrived
};

const sd_bus_vtable SniTrayService::kWatcherVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", onRegisterItem, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", onRegisterHost, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", onGetItems, 0, 0),
    SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", onGetHostRegistered, 0, 0),
    SD_BUS_PROPERTY("ProtocolVersion", "i", onGetVersion, 0, 0),
    SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
    SD_BUS_SIGNAL("StatusNotifierHostUnregistered", "", 0),
    SD_BUS_VTABLE_END,
};

SniTrayService::SniTrayService(BusRole role) : role_(role) {}

SniTrayService::~SniTrayService() {
    bus_.close();
}

bool SniTrayService::start() {
    if (!bus_.openSession()) return false;
    // The items' match slots went with the connection, and so did the unique names the items are known by
    bus_.onLost([this] {
        for (const auto& entry : entries_) reactor_.cancel(entry->refreshTimer);
        entries_.clear();
        isWatcher_ = false;
        changed.emit();
    }, [this] { return start(); });
    bus_.match(std::string("type='signal',interface='") + kItem + "'", [this](sd_bus_message* m) { onItemSignal(m); });
    bus_.match(std::string("type='signal',interface='") + kMenu + "'", [this](sd_bus_message* m) { onMenuSignal(m); });
    // What another watcher announces. Our own signals never come back to us.
    bus_.match(std::string("type='signal',interface='") + kWatcher + "',path='" + kWatcherPath + "'",
               [this](sd_bus_message* m) {
        if (isWatcher_) return;
        const std::string service = readString(m);
        const auto [name, path] = splitService(service);
        if (sd_bus_message_is_signal(m, kWatcher, "StatusNotifierItemRegistered")) {
            addItem(name, path, service);
        } else if (sd_bus_message_is_signal(m, kWatcher, "StatusNotifierItemUnregistered")) {
            for (const auto& entry : entries_) {
                if (entry->announced != service) continue;
                removeItem(entry->item.key);
                break;
            }
        }
    });
    if (role_ == BusRole::ReadOnly) {
        followForeignWatcher();
        return true;
    }
    sd_bus_add_object_vtable(bus_.get(), nullptr, kWatcherPath, kWatcher, kWatcherVtable, this);
    // Tells us when the name becomes ours after waiting in the queue, or is taken away
    bus_.match("type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',"
               "interface='org.freedesktop.DBus',member='NameAcquired'", [this](sd_bus_message* m) {
        if (readString(m) == kWatcher) becomeWatcher();
    });
    bus_.match("type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',"
               "interface='org.freedesktop.DBus',member='NameLost'", [this](sd_bus_message* m) {
        if (readString(m) == kWatcher && isWatcher_) isWatcher_ = false;
    });
    BusMessage request = bus_.methodCall("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName");
    sd_bus_message_append(request.get(), "su", kWatcher, uint32_t(0)); // neither replace nor be replaced; queue
    bus_.call(std::move(request), [this](sd_bus_message* m, const sd_bus_error* error) {
        uint32_t result = 0;
        if (error || sd_bus_message_read(m, "u", &result) < 0) return;
        if (result == 1 || result == 4) becomeWatcher();
        else followForeignWatcher();
    });
    const std::string host = "org.kde.StatusNotifierHost-" + std::to_string(getpid());
    // With a handler of our own: the default one closes the whole connection when the name is taken
    sd_bus_request_name_async(bus_.get(), nullptr, host.c_str(), SD_BUS_NAME_QUEUE,
                              [](sd_bus_message*, void*, sd_bus_error*) { return 1; }, nullptr);
    bus_.pump();
    return true;
}

void SniTrayService::becomeWatcher() {
    if (isWatcher_) return;
    isWatcher_ = true;
    // Items registered with the previous watcher re-register once they see the name change hands.
    // Those known already stay, for apps that do not.
    emitWatcherSignal("StatusNotifierHostRegistered", "");
    changed.emit();
}

void SniTrayService::followForeignWatcher() {
    BusMessage get = bus_.methodCall(kWatcher, kWatcherPath, kProperties, "Get");
    if (!get) return;
    sd_bus_message_set_auto_start(get.get(), 0);
    sd_bus_message_append(get.get(), "ss", kWatcher, "RegisteredStatusNotifierItems");
    bus_.call(std::move(get), [this](sd_bus_message* m, const sd_bus_error* error) {
        if (error || isWatcher_) return;
        for (const std::string& service : variantStrings(m)) {
            const auto [name, path] = splitService(service);
            addItem(name, path, service);
        }
    });
}

void SniTrayService::emitWatcherSignal(const char* member, const std::string& value) {
    if (value.empty()) sd_bus_emit_signal(bus_.get(), kWatcherPath, kWatcher, member, "");
    else sd_bus_emit_signal(bus_.get(), kWatcherPath, kWatcher, member, "s", value.c_str());
    bus_.pump();
}

// ---- Watcher ----

int SniTrayService::onRegisterItem(sd_bus_message* m, void* data, sd_bus_error*) {
    auto* self = static_cast<SniTrayService*>(data);
    const std::string service = readString(m), sender = sd_bus_message_get_sender(m) ? sd_bus_message_get_sender(m) : "";
    // Ayatana passes an object path, everyone else a bus name
    if (service.starts_with('/')) {
        self->addItem(sender, service, sender + service);
    } else {
        const auto [name, path] = splitService(service);
        // Other hosts expect the path in the list, like KDE's watcher writes it
        const std::string& owner = name.empty() ? sender : name;
        self->addItem(owner, path, owner + path);
    }
    return sd_bus_reply_method_return(m, "");
}

int SniTrayService::onRegisterHost(sd_bus_message* m, void* data, sd_bus_error*) {
    static_cast<SniTrayService*>(data)->emitWatcherSignal("StatusNotifierHostRegistered", "");
    return sd_bus_reply_method_return(m, "");
}

int SniTrayService::onGetItems(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void* data, sd_bus_error*) {
    sd_bus_message_open_container(reply, 'a', "s");
    for (const auto& entry : static_cast<SniTrayService*>(data)->entries_)
        sd_bus_message_append(reply, "s", entry->announced.c_str());
    return sd_bus_message_close_container(reply);
}

int SniTrayService::onGetHostRegistered(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "b", 1); // this service is a host itself
}

int SniTrayService::onGetVersion(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "i", 0);
}

// ---- Items ----

SniTrayService::Entry* SniTrayService::find(const std::string& key) const {
    for (const auto& entry : entries_)
        if (entry->item.key == key) return entry.get();
    return nullptr;
}

const TrayItem* SniTrayService::item(const std::string& key) const {
    const Entry* entry = find(key);
    return entry ? &entry->item : nullptr;
}

std::vector<const TrayItem*> SniTrayService::items() const {
    std::vector<const TrayItem*> out;
    for (const auto& entry : entries_)
        if (entry->loaded) out.push_back(&entry->item);
    return out;
}

void SniTrayService::addItem(const std::string& service, const std::string& path, const std::string& announced) {
    if (!sd_bus_service_name_is_valid(service.c_str()) || !sd_bus_object_path_is_valid(path.c_str())) return;
    // Signals carry the unique name, so that is what items are known by
    BusMessage owner = bus_.methodCall("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner");
    if (!owner) return;
    sd_bus_message_append(owner.get(), "s", service.c_str());
    bus_.call(std::move(owner), [this, path, announced](sd_bus_message* m, const sd_bus_error* error) {
        if (error) return;
        const std::string name = readString(m), key = name + path;
        if (name.empty()) return;
        if (find(key)) {
            refreshItem(key);
            return;
        }
        auto entry = std::make_unique<Entry>();
        entry->item.key = key;
        entry->item.busName = name;
        entry->item.path = path;
        entry->announced = announced;
        entries_.push_back(std::move(entry));
        entries_.back()->ownerMatch = bus_.match(
            "type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',interface='org.freedesktop.DBus',"
            "member='NameOwnerChanged',arg0=" + matchValue(name),
            [this, key](sd_bus_message*) {
                // From the loop: removing the item frees this very match
                reactor_.post([this, key] { removeItem(key); });
            });
        if (isWatcher_) emitWatcherSignal("StatusNotifierItemRegistered", announced);
        refreshItem(key);
    });
}

void SniTrayService::removeItem(const std::string& key) {
    const auto it = std::find_if(entries_.begin(), entries_.end(), [&key](const auto& e) { return e->item.key == key; });
    if (it == entries_.end()) return;
    const std::unique_ptr<Entry> gone = std::move(*it);
    entries_.erase(it);
    reactor_.cancel(gone->refreshTimer);
    if (gone->ownerMatch) {
        // Take the slot back from the bus and free it, which also removes the match rule
        sd_bus_slot_ref(gone->ownerMatch);
        sd_bus_slot_set_floating(gone->ownerMatch, 0);
        sd_bus_slot_unref(gone->ownerMatch);
        bus_.pump();
    }
    if (isWatcher_) emitWatcherSignal("StatusNotifierItemUnregistered", gone->announced);
    changed.emit();
}

void SniTrayService::refreshItem(const std::string& key) {
    const Entry* entry = find(key);
    if (!entry) return;
    bus_.getAll(entry->item.busName, entry->item.path, kItem, [this, key](sd_bus_message* m, const sd_bus_error* error) {
        Entry* e = find(key);
        if (!e) return;
        if (error) {
            // Gone, or not an item at all
            if (!e->loaded) removeItem(key);
            return;
        }
        const bool wasLoaded = e->loaded;
        const TrayItem before = e->item;
        readItem(*e, m);
        e->loaded = true;
        if (!wasLoaded || !sameTrayItem(before, e->item)) changed.emit();
    });
}

// An app that animates its icon sends several signals at once
void SniTrayService::refreshSoon(const std::string& key) {
    Entry* entry = find(key);
    if (!entry || entry->refreshTimer) return;
    entry->refreshTimer = reactor_.after(15, [this, key] {
        if (Entry* e = find(key)) e->refreshTimer = 0;
        refreshItem(key);
    });
}

void SniTrayService::readItem(Entry& entry, sd_bus_message* m) {
    TrayItem next;
    next.key = entry.item.key;
    next.busName = entry.item.busName;
    next.path = entry.item.path;
    next.status = "Active";
    readProperties(m, [&next](const std::string& key, sd_bus_message* v) {
        if (key == "Id") next.id = variantString(v);
        else if (key == "Title") next.title = variantString(v);
        else if (key == "Category") next.category = variantString(v);
        else if (key == "Status") next.status = variantString(v, "Active");
        else if (key == "IconName") next.iconName = variantString(v);
        else if (key == "AttentionIconName") next.attentionIconName = variantString(v);
        else if (key == "OverlayIconName") next.overlayIconName = variantString(v);
        else if (key == "IconThemePath") next.iconThemePath = variantString(v);
        else if (key == "IconPixmap") next.iconPixmaps = readPixmaps(v);
        else if (key == "AttentionIconPixmap") next.attentionPixmaps = readPixmaps(v);
        else if (key == "OverlayIconPixmap") next.overlayPixmaps = readPixmaps(v);
        else if (key == "Menu") next.menuPath = variantString(v);
        else if (key == "ItemIsMenu") next.itemIsMenu = variantBool(v);
        else if (key == "ToolTip") {
            const char* contents = nullptr;
            char type = 0;
            sd_bus_message_peek_type(v, &type, &contents);
            if (!contents || std::strcmp(contents, "(sa(iiay)ss)") != 0) {
                sd_bus_message_skip(v, "v");
                return;
            }
            sd_bus_message_enter_container(v, 'v', "(sa(iiay)ss)");
            sd_bus_message_enter_container(v, 'r', "sa(iiay)ss");
            sd_bus_message_skip(v, "sa(iiay)");
            next.tooltipTitle = readString(v);
            next.tooltipText = readString(v);
            sd_bus_message_exit_container(v);
            sd_bus_message_exit_container(v);
        } else {
            sd_bus_message_skip(v, "v");
        }
    });
    if (next.menuPath == "/" || next.menuPath == "/NO_DBUSMENU") next.menuPath.clear();
    entry.item = std::move(next);
}

void SniTrayService::onItemSignal(sd_bus_message* m) {
    const char* sender = sd_bus_message_get_sender(m);
    const char* path = sd_bus_message_get_path(m);
    if (sender && path) refreshSoon(std::string(sender) + path);
}

void SniTrayService::onMenuSignal(sd_bus_message* m) {
    const char* sender = sd_bus_message_get_sender(m);
    const char* path = sd_bus_message_get_path(m);
    if (!sender || !path) return;
    std::vector<std::string> keys;
    for (const auto& entry : entries_)
        if (entry->item.busName == sender && entry->item.menuPath == path) keys.push_back(entry->item.key);
    for (const std::string& key : keys) menuChanged.emit(key);
}

ImagePtr SniTrayService::icon(const std::string& key, int size, IconResolver& icons, Alpha alpha) const {
    const TrayItem* item = this->item(key);
    if (!item) return nullptr;
    const auto pick = [&](const std::string& name, const std::vector<ImagePtr>& pixmaps) -> ImagePtr {
        // The theme first, so tray icons match the rest of the desktop
        if (!name.empty())
            if (ImagePtr image = icons.load(name, size, alpha, {item->iconThemePath})) return image;
        const RgbaImage* best = nullptr;
        for (const ImagePtr& p : pixmaps) {
            // The smallest that is large enough, or else the largest
            const bool better = !best || (best->width < size ? p->width > best->width
                                                             : p->width >= size && p->width < best->width);
            if (better) best = p.get();
        }
        return best ? IconResolver::scale(*best, size, alpha) : nullptr;
    };
    if (item->status == "NeedsAttention")
        if (ImagePtr image = pick(item->attentionIconName, item->attentionPixmaps)) return image;
    if (ImagePtr image = pick(item->iconName, item->iconPixmaps)) return image;
    return icons.loadFirst({item->id, "application-x-executable"}, size, alpha);
}

// ---- Clicks ----

void SniTrayService::activate(const std::string& key, int x, int y, std::function<void()> needsMenu) {
    const TrayItem* item = this->item(key);
    if (!item) return;
    if (item->itemIsMenu) {
        if (needsMenu) needsMenu();
        return;
    }
    BusMessage m = bus_.methodCall(item->busName, item->path, kItem, "Activate");
    if (m) sd_bus_message_append(m.get(), "ii", x, y);
    bus_.call(std::move(m), [needsMenu = std::move(needsMenu)](sd_bus_message*, const sd_bus_error* error) {
        // Ayatana indicators have no Activate
        if (error && needsMenu
            && (sd_bus_error_has_name(error, SD_BUS_ERROR_UNKNOWN_METHOD)
                || sd_bus_error_has_name(error, SD_BUS_ERROR_NOT_SUPPORTED)))
            needsMenu();
    });
}

void SniTrayService::secondaryActivate(const std::string& key, int x, int y) {
    const TrayItem* item = this->item(key);
    if (!item) return;
    BusMessage m = bus_.methodCall(item->busName, item->path, kItem, "SecondaryActivate");
    if (m) sd_bus_message_append(m.get(), "ii", x, y);
    bus_.call(std::move(m));
}

void SniTrayService::contextMenu(const std::string& key, int x, int y) {
    const TrayItem* item = this->item(key);
    if (!item) return;
    BusMessage m = bus_.methodCall(item->busName, item->path, kItem, "ContextMenu");
    if (m) sd_bus_message_append(m.get(), "ii", x, y);
    bus_.call(std::move(m));
}

void SniTrayService::scroll(const std::string& key, int delta, bool horizontal) {
    const TrayItem* item = this->item(key);
    if (!item) return;
    BusMessage m = bus_.methodCall(item->busName, item->path, kItem, "Scroll");
    if (m) sd_bus_message_append(m.get(), "is", delta, horizontal ? "horizontal" : "vertical");
    bus_.call(std::move(m));
}

void SniTrayService::provideActivationToken(const std::string& key, const std::string& token) {
    const TrayItem* item = this->item(key);
    if (!item) return;
    BusMessage m = bus_.methodCall(item->busName, item->path, kItem, "ProvideXdgActivationToken");
    if (m) sd_bus_message_append(m.get(), "s", token.c_str());
    bus_.call(std::move(m)); // apps without it answer with an error, which does not matter
}

// ---- Menus ----

void SniTrayService::fetchMenu(const std::string& key, MenuReply reply, int parent) {
    const TrayItem* item = this->item(key);
    if (!item || item->menuPath.empty()) {
        if (reply) reactor_.post([reply] { reply(false, {}); });
        return;
    }
    const std::string busName = item->busName, menuPath = item->menuPath;
    BusMessage about = bus_.methodCall(busName, menuPath, kMenu, "AboutToShow");
    if (about) sd_bus_message_append(about.get(), "i", parent);
    // Whatever the answer: some apps do not implement it and still have a menu
    bus_.call(std::move(about), [this, busName, menuPath, parent, reply](sd_bus_message*, const sd_bus_error*) {
        BusMessage get = bus_.methodCall(busName, menuPath, kMenu, "GetLayout");
        if (get) sd_bus_message_append(get.get(), "iias", parent, -1, 0);
        bus_.call(std::move(get), [reply](sd_bus_message* m, const sd_bus_error* error) {
            MenuItem root;
            uint32_t revision = 0;
            const bool ok = !error && sd_bus_message_read(m, "u", &revision) > 0 && readMenuNode(m, root, 0);
            if (reply) reply(ok, root);
        });
    }, 1'500'000);
}

void SniTrayService::menuEvent(const std::string& key, int menuId, const char* type) {
    const TrayItem* item = this->item(key);
    if (!item || item->menuPath.empty()) return;
    BusMessage m = bus_.methodCall(item->busName, item->menuPath, kMenu, "Event");
    if (m) sd_bus_message_append(m.get(), "isvu", menuId, type, "i", 0, uint32_t(time(nullptr)));
    bus_.call(std::move(m));
}

void SniTrayService::clickMenuItem(const std::string& key, int menuId) { menuEvent(key, menuId, "clicked"); }
void SniTrayService::menuOpened(const std::string& key, int menuId) { menuEvent(key, menuId, "opened"); }
void SniTrayService::menuClosed(const std::string& key, int menuId) { menuEvent(key, menuId, "closed"); }

} // namespace os_services
