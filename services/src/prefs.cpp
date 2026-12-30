#include "os_services/prefs.hpp"

#include "os_services/paths.hpp"

namespace os_services {
namespace {

Json readObject(const std::string& path) {
    const auto text = readFile(path);
    auto json = text ? Json::parse(trim(*text)) : std::nullopt;
    return json && json->isObject() ? std::move(*json) : Json();
}

std::string barFile(const std::string& stateDir) { return stateDir + "/quickshell-bar-prefs.json"; }

} // namespace

bool BarPrefs::validEdge(std::string_view edge) {
    return edge == "bottom" || edge == "top" || edge == "left" || edge == "right";
}

bool BarPrefs::validCorner(std::string_view corner) { return corner == "left" || corner == "right"; }

BarPrefs BarPrefs::load(const std::string& stateDir) {
    BarPrefs prefs;
    const Json saved = readObject(barFile(stateDir));
    if (const std::string edge = saved["edge"].string(); validEdge(edge)) prefs.edge = edge;
    prefs.autoHide = saved["autoHide"].boolean(prefs.autoHide);
    if (const std::string corner = saved["windowControlsCorner"].string(); validCorner(corner))
        prefs.windowControlsCorner = corner;
    return prefs;
}

bool BarPrefs::save(const std::string& stateDir) const {
    if (!validEdge(edge) || !validCorner(windowControlsCorner)) return false;
    Json json = readObject(barFile(stateDir));
    json.set("version", 1).set("edge", edge).set("autoHide", autoHide).set("windowControlsCorner", windowControlsCorner);
    const bool ok = writeFileAtomic(barFile(stateDir), json.dump() + "\n");
    return writeFileAtomic(stateDir + "/quickshell-bar-edge", edge + "\n") && ok;
}

bool ShellPrefs::load() {
    Json next = readObject(path_);
    if (next.isNull() || next == values_) return false;
    values_ = std::move(next);
    return true;
}

bool ShellPrefs::set(std::string_view key, Json value) {
    load();
    if (values_.members().empty()) values_.set("version", 1);
    values_.set(key, std::move(value));
    return writeFileAtomic(path_, values_.dump() + "\n");
}

} // namespace os_services
