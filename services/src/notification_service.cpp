#include "os_services/notification_service.hpp"

#include "os_services/paths.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace os_services {
namespace {

constexpr const char* kName = "org.freedesktop.Notifications";
constexpr const char* kPath = "/org/freedesktop/Notifications";
constexpr int kImageMax = 4096;
constexpr size_t kTextMax = 64 * 1024;

template <typename Clock>
int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}
int64_t monotonicMs() { return nowMs<std::chrono::steady_clock>(); }

// (iiibiiay): width, height, stride, alpha, bits per sample, channels, pixels
ImagePtr readImage(sd_bus_message* m) {
    const char* contents = nullptr;
    char type = 0;
    if (sd_bus_message_peek_type(m, &type, &contents) <= 0) return nullptr;
    if (type != 'v' || !contents || std::strcmp(contents, "(iiibiiay)") != 0) {
        sd_bus_message_skip(m, "v");
        return nullptr;
    }
    int32_t width = 0, height = 0, stride = 0, bits = 0, channels = 0;
    int alpha = 0;
    const void* data = nullptr;
    size_t size = 0;
    sd_bus_message_enter_container(m, 'v', "(iiibiiay)");
    sd_bus_message_enter_container(m, 'r', "iiibiiay");
    sd_bus_message_read(m, "iiibii", &width, &height, &stride, &alpha, &bits, &channels);
    sd_bus_message_read_array(m, 'y', &data, &size);
    sd_bus_message_exit_container(m);
    sd_bus_message_exit_container(m);
    if (width <= 0 || height <= 0 || width > kImageMax || height > kImageMax || bits != 8 || channels != (alpha ? 4 : 3)
        || stride < width * channels
        || size < size_t(stride) * size_t(height - 1) + size_t(width) * size_t(channels)) // the last row may be short
        return nullptr;
    auto image = std::make_shared<RgbaImage>();
    image->width = width;
    image->height = height;
    image->premultiplied = false;
    image->pixels.resize(size_t(width) * size_t(height) * 4);
    uint8_t* out = image->pixels.data();
    for (int y = 0; y < height; y++) {
        const uint8_t* in = static_cast<const uint8_t*>(data) + size_t(stride) * size_t(y);
        for (int x = 0; x < width; x++, in += channels, out += 4) {
            std::memcpy(out, in, 3);
            out[3] = alpha ? in[3] : 255;
        }
    }
    return image;
}

} // namespace

const sd_bus_vtable NotificationService::kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", onNotify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", onClose, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", onCapabilities, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", onServerInformation, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_SIGNAL("ActivationToken", "us", 0),
    SD_BUS_VTABLE_END,
};

bool NotificationService::start() {
    if (!bus_.openSession()) return false;
    if (role_ == BusRole::ReadOnly) return true;
    sd_bus_add_object_vtable(bus_.get(), nullptr, kPath, kName, kVtable, this);
    const std::string rule = "type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',"
                             "interface='org.freedesktop.DBus',member=";
    bus_.match(rule + "'NameAcquired'", [this](sd_bus_message* m) {
        if (readString(m) != kName) return;
        isServer_ = true;
        changed.emit();
    });
    bus_.match(rule + "'NameLost'", [this](sd_bus_message* m) {
        if (readString(m) == kName) isServer_ = false;
    });
    BusMessage request = bus_.methodCall("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName");
    sd_bus_message_append(request.get(), "su", kName, uint32_t(0)); // neither replace nor be replaced; queue
    bus_.call(std::move(request));
    return true;
}

// Apps send markup although the capability is not announced
std::string NotificationService::plainText(std::string_view markup) {
    static constexpr std::string_view kTags[] = {"b", "i", "u", "a", "img", "br", "p", "span"};
    static constexpr std::pair<std::string_view, std::string_view> kEntities[] = {
        {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&#39;", "'"}, {"&nbsp;", " "}};
    std::string out;
    for (size_t i = 0; i < markup.size();) {
        if (markup[i] == '<') {
            size_t at = i + 1;
            if (at < markup.size() && markup[at] == '/') at++;
            const size_t nameEnd = markup.find_first_of(" />\t\n", at);
            const size_t end = markup.find('>', at);
            const std::string tag = nameEnd == markup.npos ? "" : toLowerAscii(markup.substr(at, nameEnd - at));
            // "a < b" and "<unknown>" are text
            if (end != markup.npos && std::find(std::begin(kTags), std::end(kTags), tag) != std::end(kTags)) {
                if (tag == "br") out += '\n';
                i = end + 1;
                continue;
            }
        } else if (markup[i] == '&') {
            const auto entity = std::find_if(std::begin(kEntities), std::end(kEntities), [&](const auto& e) {
                return markup.substr(i).starts_with(e.first);
            });
            if (entity != std::end(kEntities)) {
                out += entity->second;
                i += entity->first.size();
                continue;
            }
        }
        out += markup[i++];
    }
    return out;
}

int NotificationService::onNotify(sd_bus_message* m, void* data, sd_bus_error*) {
    auto* self = static_cast<NotificationService*>(data);
    Notification n;
    uint32_t replaces = 0;
    int32_t timeout = -1;
    n.appName = readString(m);
    sd_bus_message_read(m, "u", &replaces);
    n.appIcon = readString(m);
    n.summary = plainText(readString(m).substr(0, kTextMax));
    n.body = plainText(readString(m).substr(0, kTextMax));
    if (sd_bus_message_enter_container(m, 'a', "s") > 0) {
        const char* key = nullptr;
        const char* label = nullptr;
        while (sd_bus_message_read_basic(m, 's', &key) > 0 && sd_bus_message_read_basic(m, 's', &label) > 0) {
            if (std::strcmp(key, "default") == 0) n.hasDefaultAction = true;
            n.actions.push_back({key, label});
        }
        sd_bus_message_exit_container(m);
    }
    ImagePtr legacyImage;
    readProperties(m, [&n, &legacyImage](const std::string& key, sd_bus_message* v) {
        if (key == "urgency") n.urgency = Notification::Urgency(std::clamp<int64_t>(variantInteger(v, 1), 0, 2));
        else if (key == "desktop-entry") n.desktopEntry = variantString(v);
        else if (key == "category") n.category = variantString(v);
        else if (key == "x-canonical-private-synchronous") n.replaceTag = variantString(v);
        else if (key == "image-path" || key == "image_path") n.imagePath = variantString(v);
        else if (key == "transient") n.transient = variantBool(v);
        else if (key == "resident") n.resident = variantBool(v);
        else if (key == "value") n.progress = int(std::clamp<int64_t>(variantInteger(v, -1), -1, 100));
        else if (key == "image-data" || key == "image_data") n.image = readImage(v);
        else if (key == "icon_data") legacyImage = readImage(v);
        else sd_bus_message_skip(v, "v");
    });
    // icon_data is the last resort of the specification, below every path
    if (!n.image && n.imagePath.empty() && n.appIcon.empty()) n.image = legacyImage;
    if (const int r = sd_bus_message_read(m, "i", &timeout); r < 0) return r;

    if (!replaces && !n.replaceTag.empty())
        for (const auto* list : {&self->toasts_, &self->history_})
            for (const Notification& old : *list)
                if (old.replaceTag == n.replaceTag && old.appName == n.appName) replaces = old.id;
    if (replaces) {
        n.id = replaces; // also when it is long gone: scripts pick fixed ids for their own OSDs
    } else {
        do self->lastId_++;
        while (self->lastId_ == 0 || self->known(self->lastId_));
        n.id = self->lastId_;
    }
    n.receivedMs = nowMs<std::chrono::system_clock>();
    const bool stays = timeout == 0 || (timeout < 0 && n.urgency == Notification::Urgency::Critical);
    n.expiresMs = stays ? 0 : monotonicMs() + (timeout > 0 ? timeout : kToastMs);
    const uint32_t id = n.id;
    // The app must learn the id before any signal about it
    const int r = sd_bus_reply_method_return(m, "u", id);
    self->push(std::move(n));
    return r;
}

int NotificationService::onClose(sd_bus_message* m, void* data, sd_bus_error*) {
    auto* self = static_cast<NotificationService*>(data);
    uint32_t id = 0;
    sd_bus_message_read(m, "u", &id);
    const int r = sd_bus_reply_method_return(m, "");
    if (!self->open_.contains(id)) return r;
    // The app withdrew it: drop the toast, keep the text in the history
    std::erase_if(self->toasts_, [id](const Notification& n) { return n.id == id; });
    if (Notification* n = self->find(id)) n->closed = true;
    self->emitClosed(id, CloseReason::ByApp);
    self->scheduleExpiry();
    self->changed.emit();
    return r;
}

int NotificationService::onCapabilities(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "as", 5, "body", "actions", "icon-static", "persistence",
                                      "x-canonical-private-synchronous");
}

int NotificationService::onServerInformation(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "ssss", "os-shell", "libos-services", "1.0", "1.2");
}

bool NotificationService::known(uint32_t id) const {
    const auto same = [id](const Notification& n) { return n.id == id; };
    return std::any_of(toasts_.begin(), toasts_.end(), same) || std::any_of(history_.begin(), history_.end(), same);
}

Notification* NotificationService::find(uint32_t id) {
    for (auto* list : {&toasts_, &history_})
        for (Notification& n : *list)
            if (n.id == id) return &n;
    return nullptr;
}

void NotificationService::push(Notification n) {
    const uint32_t id = n.id;
    const auto same = [id](const Notification& other) { return other.id == id; };
    open_[id] = true;
    std::erase_if(toasts_, same);
    std::erase_if(history_, same);
    if (!n.transient) history_.insert(history_.begin(), n);
    if (!dnd_) toasts_.insert(toasts_.begin(), n);
    std::vector<uint32_t> dropped;
    while (history_.size() > kHistoryMax) {
        dropped.push_back(history_.back().id);
        history_.pop_back();
    }
    while (toasts_.size() > kToastsMax) {
        dropped.push_back(toasts_.back().id);
        toasts_.pop_back();
    }
    dropped.push_back(id); // a transient one while DND is on is shown nowhere
    for (const uint32_t gone : dropped) release(gone, CloseReason::Expired);
    scheduleExpiry();
    received.emit(n);
    changed.emit();
}

void NotificationService::emitClosed(uint32_t id, CloseReason reason) {
    if (!open_.erase(id) || !bus_) return;
    sd_bus_emit_signal(bus_.get(), kPath, kName, "NotificationClosed", "uu", id, uint32_t(reason));
    bus_.pump();
}

void NotificationService::release(uint32_t id, CloseReason reason) {
    if (!known(id)) emitClosed(id, reason);
}

void NotificationService::setDnd(bool enabled) {
    if (dnd_ == enabled) return;
    dnd_ = enabled;
    changed.emit();
}

void NotificationService::dismissToast(uint32_t id) {
    if (!std::erase_if(toasts_, [id](const Notification& n) { return n.id == id; })) return;
    release(id, CloseReason::Dismissed);
    scheduleExpiry();
    changed.emit();
}

void NotificationService::remove(uint32_t id) {
    if (!known(id)) return;
    for (auto* list : {&toasts_, &history_}) std::erase_if(*list, [id](const Notification& n) { return n.id == id; });
    emitClosed(id, CloseReason::Dismissed);
    scheduleExpiry();
    changed.emit();
}

void NotificationService::clear() {
    toasts_.clear();
    history_.clear();
    while (!open_.empty()) emitClosed(open_.begin()->first, CloseReason::Dismissed);
    scheduleExpiry();
    changed.emit();
}

void NotificationService::invokeAction(uint32_t id, const std::string& key, const std::string& activationToken) {
    const Notification* n = find(id);
    if (!n || !open_.contains(id) || !bus_) return;
    if (std::none_of(n->actions.begin(), n->actions.end(), [&key](const auto& a) { return a.key == key; })) return;
    const bool resident = n->resident;
    if (!activationToken.empty())
        sd_bus_emit_signal(bus_.get(), kPath, kName, "ActivationToken", "us", id, activationToken.c_str());
    sd_bus_emit_signal(bus_.get(), kPath, kName, "ActionInvoked", "us", id, key.c_str());
    bus_.pump();
    if (!resident) remove(id);
}

void NotificationService::setHovered(bool hovered) {
    if (hovered_ == hovered) return;
    hovered_ = hovered;
    if (hovered) {
        hoverStart_ = monotonicMs();
        reactor_.cancel(expiryTimer_);
        return;
    }
    const int64_t paused = monotonicMs() - hoverStart_;
    for (Notification& n : toasts_)
        if (n.expiresMs) n.expiresMs += paused;
    scheduleExpiry();
}

// One timer, aimed at the next toast to expire
void NotificationService::scheduleExpiry() {
    reactor_.cancel(expiryTimer_);
    if (hovered_) return;
    int64_t next = 0;
    for (const Notification& n : toasts_)
        if (n.expiresMs && (!next || n.expiresMs < next)) next = n.expiresMs;
    if (next) expiryTimer_ = reactor_.after(int(std::max<int64_t>(0, next - monotonicMs())), [this] { expire(); });
}

void NotificationService::expire() {
    const int64_t now = monotonicMs();
    std::vector<uint32_t> gone;
    std::erase_if(toasts_, [&](const Notification& n) {
        const bool over = n.expiresMs && n.expiresMs <= now;
        if (over) gone.push_back(n.id);
        return over;
    });
    for (const uint32_t id : gone) release(id, CloseReason::Expired);
    scheduleExpiry();
    if (!gone.empty()) changed.emit();
}

ImagePtr NotificationService::icon(const Notification& n, int size, IconResolver& icons, Alpha alpha) {
    if (n.image) return IconResolver::scale(*n.image, size, alpha);
    std::vector<std::string> names;
    for (const std::string& name : {n.imagePath, n.appIcon, n.desktopEntry, n.appName, toLowerAscii(n.appName)})
        if (!name.empty()) names.push_back(name);
    names.push_back("preferences-desktop-notification");
    return icons.loadFirst(names, size, alpha);
}

} // namespace os_services
