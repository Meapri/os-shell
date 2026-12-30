#!/usr/bin/env python3
"""Stand-ins on the sandbox's private buses: `system` is BlueZ and power-profiles-daemon, `player` a media player."""
import sys
import time

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

PROPS = "org.freedesktop.DBus.Properties"
PROFILES = "org.freedesktop.UPower.PowerProfiles"
PLAYER = "org.mpris.MediaPlayer2.Player"


class Blue(dbus.service.Object):
    @dbus.service.method("org.freedesktop.DBus.ObjectManager", out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        return {
            dbus.ObjectPath("/org/bluez/hci0"): {"org.bluez.Adapter1": {"Powered": True}},
            dbus.ObjectPath("/org/bluez/hci0/dev"): {"org.bluez.Device1": {
                "Address": "00:11:22:33:44:55", "Alias": "Galaxy Buds", "Icon": "audio-headset", "Connected": True, "Paired": True}},
            dbus.ObjectPath("/org/bluez/hci0/keys"): {"org.bluez.Device1": {
                "Address": "00:11:22:33:44:66", "Alias": "Magic Keyboard", "Icon": "input-keyboard", "Connected": False, "Paired": True}},
        }


class Profiles(dbus.service.Object):
    def properties(self):
        profiles = [{"Profile": name} for name in ("power-saver", "balanced", "performance")]
        return {"ActiveProfile": "balanced", "Profiles": dbus.Array(profiles, signature="a{sv}")}

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, _):
        return self.properties()


class Player(dbus.service.Object):
    status, track = "Playing", 0
    position, since = 72e6, time.monotonic() # where it was at that time, in microseconds
    songs = [("밤편지", "아이유"), ("Midnight City", "M83")]

    def properties(self, interface):
        if interface == "org.mpris.MediaPlayer2":
            return {"Identity": "Music", "DesktopEntry": "music"}
        title, artist = self.songs[self.track % 2]
        return {
            "PlaybackStatus": self.status, "CanPlay": True, "CanPause": True, "CanGoNext": True, "CanGoPrevious": True, "CanSeek": True,
            "Metadata": dbus.Dictionary({
                "mpris:trackid": dbus.ObjectPath(f"/track/{self.track}"), "mpris:length": dbus.Int64(200000000), "xesam:title": title,
                "xesam:artist": dbus.Array([artist], signature="s"), "mpris:artUrl": "file:///tmp/fake/cover.png"}, signature="sv"),
        }

    def now(self):
        return self.position + (time.monotonic() - self.since) * 1e6 * (self.status == "Playing")

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return dbus.Int64(self.now()) if name == "Position" else self.properties(interface)[name]

    def announce(self, name):
        self.PropertiesChanged(PLAYER, {name: self.properties(PLAYER)[name]}, [])

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        return self.properties(interface)

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    @dbus.service.method(PLAYER)
    def PlayPause(self):
        self.position, self.since = self.now(), time.monotonic()
        self.status = "Paused" if self.status == "Playing" else "Playing"
        self.announce("PlaybackStatus")

    @dbus.service.method(PLAYER)
    def Next(self):
        self.track += 1
        self.position, self.since = 0, time.monotonic()
        self.announce("Metadata")

    Previous = dbus.service.method(PLAYER)(lambda self: self.Next())


DBusGMainLoop(set_as_default=True)
if sys.argv[1] == "system":
    bus = dbus.SystemBus()
    held = [dbus.service.BusName("org.bluez", bus), dbus.service.BusName(PROFILES, bus)]
    objects = [Blue(bus, "/"), Profiles(bus, "/org/freedesktop/UPower/PowerProfiles")]
else:
    bus = dbus.SessionBus()
    objects = [Player(bus, "/org/mpris/MediaPlayer2")]
    held = [dbus.service.BusName("org.mpris.MediaPlayer2.music", bus)]
GLib.MainLoop().run()
