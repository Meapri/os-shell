// Notification daemon: org.freedesktop.Notifications, specification 1.2.
#pragma once

#include "os_services/bus.hpp"
#include "os_services/icon_resolver.hpp"
#include "os_services/reactor.hpp"
#include "os_services/service.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace os_services {

struct NotificationAction {
    std::string key, label;
};

struct Notification {
    enum class Urgency { Low, Normal, Critical };

    uint32_t id = 0;
    std::string appName, appIcon, summary;
    std::string body; // plain text: markup removed, entities decoded
    std::string desktopEntry, category, imagePath;
    std::string replaceTag; // volume OSDs and the like: a new one takes the place of the last
    ImagePtr image; // picture sent along with the notification, straight alpha
    std::vector<NotificationAction> actions; // buttons; "default" is a click on the notification
    bool hasDefaultAction = false;
    Urgency urgency = Urgency::Normal;
    bool transient = false; // not kept in the history
    bool resident = false;  // stays after an action
    int progress = -1;      // 0–100 from the "value" hint
    int64_t receivedMs = 0; // wall clock
    int64_t expiresMs = 0;  // monotonic; 0: the toast stays until dismissed
    bool closed = false;    // the app no longer listens; its actions do nothing
};

class NotificationService final : public Service {
public:
    enum class CloseReason : uint32_t { Expired = 1, Dismissed = 2, ByApp = 3, Undefined = 4 };

    static constexpr size_t kToastsMax = 4;
    static constexpr size_t kHistoryMax = 20;
    static constexpr int kToastMs = 4500;

    // ActiveShell owns the name, or takes over when the running daemon exits. ReadOnly never asks.
    explicit NotificationService(BusRole role = BusRole::ReadOnly) : role_(role) {}
    ~NotificationService() override { bus_.close(); }

    const char* name() const override { return "notifications"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    bool start();
    bool isServer() const { return isServer_; }

    Signal<> changed;                        // toasts, history or DND
    Signal<const Notification&> received;    // new or updated, also while DND is on

    // Newest first
    const std::vector<Notification>& toasts() const { return toasts_; }
    const std::vector<Notification>& history() const { return history_; }

    bool dnd() const { return dnd_; }
    void setDnd(bool enabled); // keeps notifications out of the toasts; they still reach the history

    void dismissToast(uint32_t id);  // off the screen; stays in the history
    void remove(uint32_t id);        // everywhere, and tells the app
    void clear();                    // everything, and tells the apps
    // Runs the action in the app. The token lets the app raise its window under Wayland.
    void invokeAction(uint32_t id, const std::string& key = "default", const std::string& activationToken = {});
    // Toasts do not expire while the pointer rests on them
    void setHovered(bool hovered);

    // The picture for a toast: sent image, image path, app icon, then the app's own icon
    static ImagePtr icon(const Notification& notification, int size, IconResolver& icons,
                         Alpha alpha = Alpha::Premultiplied);
    static std::string plainText(std::string_view markup);

private:
    static const sd_bus_vtable kVtable[];
    static int onNotify(sd_bus_message* m, void* self, sd_bus_error*);
    static int onClose(sd_bus_message* m, void* self, sd_bus_error*);
    static int onCapabilities(sd_bus_message* m, void* self, sd_bus_error*);
    static int onServerInformation(sd_bus_message* m, void* self, sd_bus_error*);

    void push(Notification notification);
    void emitClosed(uint32_t id, CloseReason reason);
    bool known(uint32_t id) const;
    Notification* find(uint32_t id);
    // Tells the app once no list shows the notification any more
    void release(uint32_t id, CloseReason reason);
    void scheduleExpiry();
    void expire();

    BusRole role_;
    Reactor reactor_;
    Bus bus_{reactor_};
    bool isServer_ = false, dnd_ = false, hovered_ = false;
    int64_t hoverStart_ = 0;
    uint32_t lastId_ = 0;
    std::vector<Notification> toasts_, history_;
    std::map<uint32_t, bool> open_; // notifications the app has not been told are closed
    Reactor::Id expiryTimer_ = 0;
};

} // namespace os_services
