#include "os_services/bus.hpp"

#include <sys/epoll.h>

#include <ctime>
#include <mutex>
#include <unordered_map>

namespace os_services {
namespace {

uint64_t nowUs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1'000'000 + uint64_t(ts.tv_nsec) / 1000;
}

constexpr int kRetries = 8, kRetryMs = 250;
constexpr uint64_t kStableUs = 10'000'000; // after this long a connection counts as one that works

// Per-instance, kept out of the public header to preserve ABI compatibility.
struct Recovery {
    std::function<void()> lost;
    std::function<bool()> reopen;
    Reactor::Id timer = 0;
    int tries = 0;
    uint64_t openedAt = 0;
};
std::mutex gRecoveryMutex;
std::unordered_map<const Bus*, Recovery> gRecovery;

Recovery* recoveryOf(const Bus* bus) {
    const std::lock_guard lock(gRecoveryMutex);
    const auto it = gRecovery.find(bus);
    return it == gRecovery.end() ? nullptr : &it->second;
}

int onReply(sd_bus_message* m, void* data, sd_bus_error*) {
    const auto& reply = *static_cast<Bus::Reply*>(data);
    if (reply) reply(m, sd_bus_message_is_method_error(m, nullptr) ? sd_bus_message_get_error(m) : nullptr);
    return 0;
}

int onMatch(sd_bus_message* m, void* data, sd_bus_error*) {
    (*static_cast<Bus::MessageHandler*>(data))(m);
    return 0; // other matches want it too
}

} // namespace

bool Bus::openSession() {
    disconnect();
    return sd_bus_open_user(&bus_) >= 0 && attach();
}

bool Bus::openSystem() {
    disconnect();
    return sd_bus_open_system(&bus_) >= 0 && attach();
}

bool Bus::attach() {
    watch_ = reactor_.watch(sd_bus_get_fd(bus_), EPOLLIN, [this](uint32_t) { process(); });
    pump();
    return watch_ != 0;
}

void Bus::close() {
    disconnect();
    if (const auto* recovery = recoveryOf(this)) {
        reactor_.cancel(recovery->timer);
        const std::lock_guard lock(gRecoveryMutex);
        gRecovery.erase(this);
    }
}

void Bus::onLost(std::function<void()> lost, std::function<bool()> reopen) {
    const std::lock_guard lock(gRecoveryMutex);
    Recovery& recovery = gRecovery[this];
    recovery.lost = std::move(lost);
    recovery.reopen = std::move(reopen);
    recovery.openedAt = nowUs();
}

// Copies of the functions, because both may replace or forget them
void Bus::lose() {
    disconnect();
    Recovery* recovery = recoveryOf(this);
    if (!recovery) return;
    if (nowUs() - recovery->openedAt > kStableUs) recovery->tries = 0;
    retry();
    if (const auto lost = recovery->lost) lost();
}

void Bus::retry() {
    Recovery* recovery = recoveryOf(this);
    if (!recovery || recovery->tries >= kRetries) return;
    reactor_.cancel(recovery->timer);
    recovery->timer = reactor_.after(kRetryMs << recovery->tries++, [this] {
        Recovery* now = recoveryOf(this);
        if (!now) return;
        now->timer = 0;
        if (const auto reopen = now->reopen; reopen && !reopen()) retry();
    });
}

void Bus::disconnect() {
    reactor_.unwatch(watch_);
    reactor_.cancel(timer_);
    watch_ = timer_ = 0;
    timerAt_ = UINT64_MAX;
    bus_ = sd_bus_close_unref(bus_);
}

// Messages can already sit in sd-bus' own queue, where the socket no longer reports them. So
// everything that may have read from it ends in process().
void Bus::pump() {
    if (!bus_ || processing_ || pumping_) return;
    pumping_ = true;
    reactor_.post([this] {
        pumping_ = false;
        process();
    });
}

void Bus::process() {
    if (!bus_ || processing_) return;
    processing_ = true;
    int r = 1;
    for (int i = 0; i < 256 && r > 0 && bus_; i++) r = sd_bus_process(bus_, nullptr);
    processing_ = false;
    if (!bus_) return;
    if (r < 0) {
        // The bus is gone. Stop watching the dead socket, which would report EPOLLHUP forever.
        lose();
        return;
    }
    if (r > 0) pump(); // more to do, after the other sources had their turn
    update();
}

void Bus::update() {
    const int events = sd_bus_get_events(bus_);
    if (events >= 0) reactor_.modify(watch_, uint32_t(events)); // POLLIN and POLLOUT equal their EPOLL twins
    uint64_t timeout = UINT64_MAX;
    sd_bus_get_timeout(bus_, &timeout);
    if (timeout == timerAt_) return;
    reactor_.cancel(timer_);
    timer_ = 0;
    timerAt_ = timeout;
    if (timeout == UINT64_MAX) return;
    const uint64_t now = nowUs();
    timer_ = reactor_.after(timeout > now ? int((timeout - now) / 1000 + 1) : 0, [this] {
        timer_ = 0;
        timerAt_ = UINT64_MAX;
        process();
    });
}

BusMessage Bus::methodCall(const std::string& destination, const std::string& path, const char* interface,
                           const char* member) const {
    sd_bus_message* m = nullptr;
    if (bus_) sd_bus_message_new_method_call(bus_, &m, destination.c_str(), path.c_str(), interface, member);
    return BusMessage(m);
}

void Bus::call(BusMessage message, Reply reply, uint64_t timeoutUs) {
    auto* handler = new Reply(std::move(reply));
    sd_bus_slot* slot = nullptr;
    if (!bus_ || !message || sd_bus_call_async(bus_, &slot, message.get(), onReply, handler, timeoutUs) < 0) {
        // Whoever waits for the answer must not wait forever
        if (*handler)
            reactor_.post([reply = std::move(*handler)] {
                const sd_bus_error error = SD_BUS_ERROR_MAKE_CONST(SD_BUS_ERROR_DISCONNECTED, "The call could not be sent");
                reply(nullptr, &error);
            });
        delete handler;
        return;
    }
    sd_bus_slot_set_destroy_callback(slot, [](void* data) { delete static_cast<Reply*>(data); });
    sd_bus_slot_set_floating(slot, 1);
    sd_bus_slot_unref(slot);
    pump();
}

void Bus::callSimple(const std::string& destination, const std::string& path, const char* interface, const char* member,
                     Reply reply) {
    call(methodCall(destination, path, interface, member), std::move(reply));
}

void Bus::getAll(const std::string& destination, const std::string& path, const char* interface, Reply reply) {
    BusMessage m = methodCall(destination, path, "org.freedesktop.DBus.Properties", "GetAll");
    if (m) sd_bus_message_append(m.get(), "s", interface);
    call(std::move(m), std::move(reply));
}

sd_bus_slot* Bus::match(const std::string& rule, MessageHandler handler) {
    if (!bus_) return nullptr;
    auto* data = new MessageHandler(std::move(handler));
    sd_bus_slot* slot = nullptr;
    if (sd_bus_add_match_async(bus_, &slot, rule.c_str(), onMatch, nullptr, data) < 0) {
        delete data;
        return nullptr;
    }
    sd_bus_slot_set_destroy_callback(slot, [](void* d) { delete static_cast<MessageHandler*>(d); });
    // Floating: the bus owns the slot and frees it on close
    sd_bus_slot_set_floating(slot, 1);
    sd_bus_slot_unref(slot);
    pump();
    return slot;
}

void Bus::send(sd_bus_message* signal) {
    if (!bus_ || !signal) return;
    sd_bus_send(bus_, signal, nullptr);
    pump();
}

std::string readString(sd_bus_message* m) {
    const char* value = nullptr;
    char type = 0;
    if (sd_bus_message_peek_type(m, &type, nullptr) <= 0 || (type != 's' && type != 'o' && type != 'g')) return {};
    return sd_bus_message_read_basic(m, type, &value) > 0 && value ? value : "";
}

bool readProperties(sd_bus_message* m, const std::function<void(const std::string&, sd_bus_message*)>& visit) {
    if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return false;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const std::string key = readString(m);
        visit(key, m);
        if (sd_bus_message_exit_container(m) < 0) return false; // the visitor left something unread
    }
    return sd_bus_message_exit_container(m) >= 0;
}

namespace {

// Enters a variant when `accepts` likes its content type; skips it otherwise
bool enterVariant(sd_bus_message* m, std::string_view accepts, char& type) {
    const char* contents = nullptr;
    char container = 0;
    if (sd_bus_message_peek_type(m, &container, &contents) <= 0) return false;
    if (container == 'v' && contents && contents[0] && !contents[1] && accepts.find(contents[0]) != accepts.npos) {
        type = contents[0];
        return sd_bus_message_enter_container(m, 'v', contents) > 0;
    }
    sd_bus_message_skip(m, container == 'v' ? "v" : nullptr);
    return false;
}

} // namespace

std::string variantString(sd_bus_message* m, std::string fallback) {
    char type;
    if (!enterVariant(m, "sog", type)) return fallback;
    std::string out = readString(m);
    sd_bus_message_exit_container(m);
    return out;
}

bool variantBool(sd_bus_message* m, bool fallback) {
    char type;
    if (!enterVariant(m, "b", type)) return fallback;
    int value = fallback;
    sd_bus_message_read_basic(m, 'b', &value);
    sd_bus_message_exit_container(m);
    return value != 0;
}

int64_t variantInteger(sd_bus_message* m, int64_t fallback) {
    char type;
    if (!enterVariant(m, "ynqiuxt", type)) return fallback;
    union {
        uint8_t y;
        int16_t n;
        uint16_t q;
        int32_t i;
        uint32_t u;
        int64_t x;
        uint64_t t;
    } value{};
    sd_bus_message_read_basic(m, type, &value);
    sd_bus_message_exit_container(m);
    switch (type) {
    case 'y': return value.y;
    case 'n': return value.n;
    case 'q': return value.q;
    case 'i': return value.i;
    case 'u': return value.u;
    case 'x': return value.x;
    default: return value.t > uint64_t(INT64_MAX) ? INT64_MAX : int64_t(value.t);
    }
}

double variantDouble(sd_bus_message* m, double fallback) {
    char type;
    if (!enterVariant(m, "d", type)) return fallback;
    double value = fallback;
    sd_bus_message_read_basic(m, 'd', &value);
    sd_bus_message_exit_container(m);
    return value;
}

std::vector<std::string> variantStrings(sd_bus_message* m) {
    std::vector<std::string> out;
    const char* contents = nullptr;
    char type = 0;
    if (sd_bus_message_peek_type(m, &type, &contents) <= 0) return out;
    if (type != 'v' || !contents || std::string_view(contents) != "as") {
        sd_bus_message_skip(m, type == 'v' ? "v" : nullptr);
        return out;
    }
    sd_bus_message_enter_container(m, 'v', "as");
    sd_bus_message_enter_container(m, 'a', "s");
    const char* item = nullptr;
    while (sd_bus_message_read_basic(m, 's', &item) > 0) out.emplace_back(item);
    sd_bus_message_exit_container(m);
    sd_bus_message_exit_container(m);
    return out;
}

std::string matchValue(const std::string& value) {
    std::string out = "'";
    for (const char c : value) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

} // namespace os_services
