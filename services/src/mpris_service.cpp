#include "os_services/mpris_service.hpp"

#include <algorithm>
#include <cstring>

namespace os_services {
namespace {

constexpr std::string_view kPrefix = "org.mpris.MediaPlayer2.";
constexpr const char* kPath = "/org/mpris/MediaPlayer2";
constexpr const char* kRoot = "org.mpris.MediaPlayer2";
constexpr const char* kPlayer = "org.mpris.MediaPlayer2.Player";

// playerctld mirrors other players and would show everything twice
bool isPlayer(const std::string& name) {
    return name.starts_with(kPrefix) && name != "org.mpris.MediaPlayer2.playerctld";
}

} // namespace

struct MprisService::Entry {
    MediaPlayer player;
    std::string owner;      // unique name, which signals come from
    uint64_t lastPlayed = 0; // order in which players started
    bool loaded = false;
};

MprisService::MprisService() = default;
MprisService::~MprisService() { bus_.close(); }

bool MprisService::start() {
    if (!bus_.openSession()) return false;
    bus_.onLost([this] {
        if (entries_.empty()) return;
        entries_.clear();
        changed.emit();
    }, [this] { return start(); });
    bus_.match("type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',interface='org.freedesktop.DBus',"
               "member='NameOwnerChanged',arg0namespace='org.mpris.MediaPlayer2'", [this](sd_bus_message* m) {
        const std::string name = readString(m), before = readString(m), now = readString(m);
        if (!isPlayer(name)) return;
        if (!before.empty()) remove(name);
        if (!now.empty()) add(name, now);
    });
    bus_.match(std::string("type='signal',path='") + kPath
                   + "',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'",
               [this](sd_bus_message* m) {
        const char* sender = sd_bus_message_get_sender(m);
        const std::string interface = readString(m);
        if (!sender || (interface != kPlayer && interface != kRoot)) return;
        for (const auto& entry : entries_) {
            if (entry->owner != sender) continue;
            const MediaPlayer before = entry->player;
            if (interface == kPlayer) readPlayer(*entry, m);
            // Some players only say what became outdated
            const char* invalidated = nullptr;
            // One that did not answer the first time has more to say than what changed
            bool stale = interface == kRoot || !entry->loaded;
            if (!stale && sd_bus_message_enter_container(m, 'a', "s") > 0)
                while (sd_bus_message_read_basic(m, 's', &invalidated) > 0) stale = true;
            if (stale) refresh(entry->player.busName);
            if (entry->loaded && entry->player != before) changed.emit();
            return;
        }
    });
    bus_.callSimple("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames",
                    [this](sd_bus_message* m, const sd_bus_error* error) {
        if (error || sd_bus_message_enter_container(m, 'a', "s") <= 0) return;
        const char* raw = nullptr;
        while (sd_bus_message_read_basic(m, 's', &raw) > 0) {
            const std::string name = raw;
            if (!isPlayer(name)) continue;
            BusMessage owner = bus_.methodCall("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner");
            sd_bus_message_append(owner.get(), "s", raw);
            bus_.call(std::move(owner), [this, name](sd_bus_message* reply, const sd_bus_error* failed) {
                if (!failed) add(name, readString(reply));
            });
        }
    });
    return true;
}

MprisService::Entry* MprisService::find(const std::string& busName) const {
    for (const auto& entry : entries_)
        if (entry->player.busName == busName) return entry.get();
    return nullptr;
}

void MprisService::add(const std::string& busName, const std::string& owner) {
    if (owner.empty()) return;
    if (Entry* known = find(busName)) {
        known->owner = owner;
    } else {
        auto entry = std::make_unique<Entry>();
        entry->player.busName = busName;
        entry->owner = owner;
        entries_.push_back(std::move(entry));
    }
    refresh(busName);
}

void MprisService::remove(const std::string& busName) {
    if (std::erase_if(entries_, [&busName](const auto& e) { return e->player.busName == busName; })) changed.emit();
}

void MprisService::refresh(const std::string& busName) {
    bus_.getAll(busName, kPath, kRoot, [this, busName](sd_bus_message* m, const sd_bus_error* error) {
        Entry* entry = find(busName);
        if (!entry || error) return;
        readProperties(m, [entry](const std::string& key, sd_bus_message* v) {
            if (key == "Identity") entry->player.identity = variantString(v);
            else if (key == "DesktopEntry") entry->player.desktopEntry = variantString(v);
            else sd_bus_message_skip(v, "v");
        });
    });
    bus_.getAll(busName, kPath, kPlayer, [this, busName](sd_bus_message* m, const sd_bus_error* error) {
        Entry* entry = find(busName);
        if (!entry || error) return;
        const bool wasLoaded = entry->loaded;
        const MediaPlayer before = entry->player;
        readPlayer(*entry, m);
        entry->loaded = true;
        if (!wasLoaded || entry->player != before) changed.emit();
    });
}

void MprisService::readPlayer(Entry& entry, sd_bus_message* m) {
    MediaPlayer& p = entry.player;
    readProperties(m, [this, &entry, &p](const std::string& key, sd_bus_message* v) {
        if (key == "PlaybackStatus") {
            const std::string status = variantString(v);
            const bool before = p.playing();
            p.status = status == "Playing" ? MediaPlayer::Status::Playing
                : status == "Paused"       ? MediaPlayer::Status::Paused
                                           : MediaPlayer::Status::Stopped;
            if (p.playing() && !before) entry.lastPlayed = ++clock_;
        } else if (key == "CanPlay") p.canPlay = variantBool(v);
        else if (key == "CanPause") p.canPause = variantBool(v);
        else if (key == "CanGoNext") p.canGoNext = variantBool(v);
        else if (key == "CanGoPrevious") p.canGoPrevious = variantBool(v);
        else if (key == "CanSeek") p.canSeek = variantBool(v);
        else if (key == "Metadata") {
            const char* contents = nullptr;
            char type = 0;
            sd_bus_message_peek_type(v, &type, &contents);
            if (!contents || std::strcmp(contents, "a{sv}") != 0) {
                sd_bus_message_skip(v, "v");
                return;
            }
            // Always complete: what is missing belongs to the previous track
            p.trackId = p.title = p.artist = p.album = p.artUrl = p.url = "";
            p.lengthUs = 0;
            sd_bus_message_enter_container(v, 'v', "a{sv}");
            readProperties(v, [&p](const std::string& field, sd_bus_message* f) {
                if (field == "mpris:trackid") p.trackId = variantString(f);
                else if (field == "mpris:length") p.lengthUs = variantInteger(f);
                else if (field == "mpris:artUrl") p.artUrl = variantString(f);
                else if (field == "xesam:title") p.title = variantString(f);
                else if (field == "xesam:album") p.album = variantString(f);
                else if (field == "xesam:url") p.url = variantString(f);
                else if (field == "xesam:artist") {
                    for (const std::string& artist : variantStrings(f)) p.artist += (p.artist.empty() ? "" : ", ") + artist;
                } else sd_bus_message_skip(f, "v");
            });
            sd_bus_message_exit_container(v);
        } else {
            sd_bus_message_skip(v, "v");
        }
    });
}

std::vector<const MediaPlayer*> MprisService::players() const {
    std::vector<const MediaPlayer*> out;
    for (const auto& entry : entries_)
        if (entry->loaded) out.push_back(&entry->player);
    return out;
}

const MprisService::Entry* MprisService::target(const std::string& busName) const {
    if (!busName.empty()) return find(busName);
    const Entry* best = nullptr;
    for (const auto& entry : entries_) {
        if (!entry->loaded) continue;
        const auto rank = [](const Entry& e) { return std::pair(int(e.player.status), e.lastPlayed); };
        if (!best || rank(*entry) > rank(*best)) best = entry.get();
    }
    return best;
}

const MediaPlayer* MprisService::active() const {
    const Entry* entry = target("");
    return entry ? &entry->player : nullptr;
}

bool MprisService::command(const char* member, const std::string& busName) {
    const Entry* entry = target(busName);
    if (!entry) return false;
    bus_.callSimple(entry->player.busName, kPath, kPlayer, member, {});
    return true;
}

bool MprisService::playPause(const std::string& busName) { return command("PlayPause", busName); }

bool MprisService::next(const std::string& busName) {
    const Entry* entry = target(busName);
    return entry && entry->player.canGoNext && command("Next", busName);
}

bool MprisService::previous(const std::string& busName) {
    const Entry* entry = target(busName);
    return entry && entry->player.canGoPrevious && command("Previous", busName);
}

bool MprisService::stop(const std::string& busName) { return command("Stop", busName); }

bool MprisService::seekTo(int64_t positionUs, const std::string& busName) {
    const Entry* entry = target(busName);
    if (!entry || !entry->player.canSeek || !sd_bus_object_path_is_valid(entry->player.trackId.c_str())) return false;
    BusMessage m = bus_.methodCall(entry->player.busName, kPath, kPlayer, "SetPosition");
    if (m) sd_bus_message_append(m.get(), "ox", entry->player.trackId.c_str(), positionUs);
    bus_.call(std::move(m));
    return true;
}

void MprisService::queryPosition(std::function<void(int64_t)> reply, const std::string& busName) {
    const Entry* entry = target(busName);
    if (!entry) return;
    BusMessage m = bus_.methodCall(entry->player.busName, kPath, "org.freedesktop.DBus.Properties", "Get");
    if (m) sd_bus_message_append(m.get(), "ss", kPlayer, "Position");
    bus_.call(std::move(m), [reply = std::move(reply)](sd_bus_message* answer, const sd_bus_error* error) {
        if (!error && reply) reply(variantInteger(answer));
    });
}

} // namespace os_services
