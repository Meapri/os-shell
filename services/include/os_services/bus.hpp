// sd-bus connection driven by a Reactor.
#pragma once

#include "os_services/reactor.hpp"

#include <systemd/sd-bus.h>

#include <functional>
#include <map>
#include <memory>
#include <string>

namespace os_services {

struct MessageDeleter {
    void operator()(sd_bus_message* m) const { sd_bus_message_unref(m); }
};
using BusMessage = std::unique_ptr<sd_bus_message, MessageDeleter>;

class Bus {
public:
    // `error` is null on success
    using Reply = std::function<void(sd_bus_message* reply, const sd_bus_error* error)>;
    using MessageHandler = std::function<void(sd_bus_message*)>;

    explicit Bus(Reactor& reactor) : reactor_(reactor) {}
    ~Bus() { close(); }
    Bus(const Bus&) = delete;
    Bus& operator=(const Bus&) = delete;

    bool openSession();
    bool openSystem();
    void close();
    // For a connection that breaks by itself. `lost` runs at once: nothing of the old connection is left, neither
    // slots nor names. `reopen` follows a little later, and up to eight times at growing distances while it returns
    // false or the new connection breaks as well. Set again on each opening; close() forgets both.
    void onLost(std::function<void()> lost, std::function<bool()> reopen);
    sd_bus* get() const { return bus_; }
    explicit operator bool() const { return bus_ != nullptr; }

    BusMessage methodCall(const std::string& destination, const std::string& path, const char* interface,
                          const char* member) const;
    // Asynchronous. The handler always runs, later and never from inside call(): with an error and no message when
    // the call could not even be sent. Only close() drops the handlers.
    void call(BusMessage message, Reply reply = {}, uint64_t timeoutUs = 5'000'000);
    void callSimple(const std::string& destination, const std::string& path, const char* interface, const char* member,
                    Reply reply = {});
    void getAll(const std::string& destination, const std::string& path, const char* interface, Reply reply);

    // Subscribes with a match rule. The slot lives as long as the bus or until unref'd.
    sd_bus_slot* match(const std::string& rule, MessageHandler handler);
    void send(sd_bus_message* signal);

    // Call after using get() to queue a message from outside a bus callback
    void pump();

private:
    bool attach();
    void disconnect();
    void lose();
    void retry();
    void process();
    void update();

    Reactor& reactor_;
    sd_bus* bus_ = nullptr;
    Reactor::Id watch_ = 0, timer_ = 0;
    uint64_t timerAt_ = UINT64_MAX;
    bool processing_ = false, pumping_ = false;
};

// Readers for the containers every service meets. They leave the message after the value.
std::string readString(sd_bus_message* m);
// Enters each entry of an a{sv}; `visit` reads exactly the variant's content or skips the variant.
bool readProperties(sd_bus_message* m, const std::function<void(const std::string& key, sd_bus_message* m)>& visit);
// Variant content helpers. They skip a variant of another type and return the fallback.
std::string variantString(sd_bus_message* m, std::string fallback = {}); // s, o or g
bool variantBool(sd_bus_message* m, bool fallback = false);
int64_t variantInteger(sd_bus_message* m, int64_t fallback = 0); // any integer type
double variantDouble(sd_bus_message* m, double fallback = 0);
std::vector<std::string> variantStrings(sd_bus_message* m); // as

// Quotes a value for a match rule
std::string matchValue(const std::string& value);

} // namespace os_services
