// How dense the desktop's Liquid Glass is: 0 clear, 1 fully tinted. One number in a file of its own, which the
// compositor's glass reads when it starts, and a call that changes it while it runs.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

inline constexpr double kDefaultGlassTint = .5;

// What is out of range is moved to the nearest end; what is not a plain decimal is the default
double parseGlassTint(std::string_view text);
std::string glassTintText(double value); // "0.50"
std::string glassTintPath();             // in $XDG_STATE_HOME or ~/.local/state
double readGlassTint(const std::string &path);
bool writeGlassTint(const std::string &path, double value);

// For `hyprctl repl`. Does nothing where the plugin is not loaded.
std::string glassTintLua(double value);

// One call at a time. Values that arrive while it runs are merged, so a drag does not start a process for every
// step, and the value it ends with is always sent.
class GlassTintSender {
    public:
    using Done = std::function<void()>;
    // Starts the call, and runs `done` when the next one may start: later, never from inside
    using Send = std::function<void(const std::string &lua, Done done)>;

    explicit GlassTintSender(Send send) : send_(std::move(send)) {}
    ~GlassTintSender(); // does not keep back what still waits
    GlassTintSender(const GlassTintSender &) = delete;
    GlassTintSender &operator=(const GlassTintSender &) = delete;
    void set(double value);

    private:
    void pump();
    Send send_;
    std::optional<std::string> wanted_;
    std::string sent_;
    bool busy_ = false;
};
