// Media players: org.mpris.MediaPlayer2.*
#pragma once

#include "os_services/bus.hpp"
#include "os_services/reactor.hpp"
#include "os_services/service.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace os_services {

struct MediaPlayer {
    std::string busName; // "org.mpris.MediaPlayer2.firefox.instance_1_119"
    std::string identity, desktopEntry;
    enum class Status { Stopped, Paused, Playing } status = Status::Stopped;
    std::string trackId, title, artist, album, artUrl, url;
    int64_t lengthUs = 0;
    bool canPlay = false, canPause = false, canGoNext = false, canGoPrevious = false, canSeek = false;

    bool playing() const { return status == Status::Playing; }
    bool operator==(const MediaPlayer&) const = default;
};

class MprisService final : public Service {
public:
    MprisService();
    ~MprisService() override;

    const char* name() const override { return "mpris"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    bool start();
    Signal<> changed;

    std::vector<const MediaPlayer*> players() const;
    // The player that started playing last. While none plays, the one that last did.
    const MediaPlayer* active() const;

    // An empty name means the active player. They return false when there is none, or it cannot do that.
    bool playPause(const std::string& busName = {});
    bool next(const std::string& busName = {});
    bool previous(const std::string& busName = {});
    bool stop(const std::string& busName = {});
    bool seekTo(int64_t positionUs, const std::string& busName = {});
    // Players do not announce their position; ask while a progress bar is on screen
    void queryPosition(std::function<void(int64_t positionUs)> reply, const std::string& busName = {});

private:
    struct Entry;
    void add(const std::string& busName, const std::string& owner);
    void remove(const std::string& busName);
    void refresh(const std::string& busName);
    void readPlayer(Entry& entry, sd_bus_message* m);
    const Entry* target(const std::string& busName) const;
    Entry* find(const std::string& busName) const;
    bool command(const char* member, const std::string& busName);

    Reactor reactor_;
    Bus bus_{reactor_};
    std::vector<std::unique_ptr<Entry>> entries_;
    uint64_t clock_ = 0;
};

} // namespace os_services
