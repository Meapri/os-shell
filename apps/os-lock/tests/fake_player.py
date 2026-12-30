#!/usr/bin/env python3
"""A media player on the session bus. Logs what it is told to do."""
import sys

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

PLAYER, PROPS = "org.mpris.MediaPlayer2.Player", "org.freedesktop.DBus.Properties"
TRACKS = [("밤편지", "아이유"), ("A Rather Long Title That Does Not Fit on One Line", "Someone Else")]


class Player(dbus.service.Object):
    playing, track = True, 0

    def properties(self):
        title, artist = TRACKS[self.track]
        metadata = {"mpris:trackid": dbus.ObjectPath(f"/track/{self.track}"), "xesam:title": title,
                    "xesam:artist": dbus.Array([artist], signature="s")}
        if self.track == 0:
            metadata["mpris:artUrl"] = "file://" + sys.argv[1]
        return dbus.Dictionary({
            "PlaybackStatus": "Playing" if self.playing else "Paused", "Metadata": dbus.Dictionary(metadata, signature="sv"),
            "CanPlay": True, "CanPause": True, "CanGoNext": self.track == 0, "CanGoPrevious": True}, signature="sv")

    def said(self, what):
        print(what, flush=True)
        self.PropertiesChanged(PLAYER, self.properties(), [])

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        return self.properties() if interface == PLAYER else dbus.Dictionary({"Identity": "Fake"}, signature="sv")

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    @dbus.service.method(PLAYER)
    def PlayPause(self):
        self.playing = not self.playing
        self.said("PlayPause")

    @dbus.service.method(PLAYER)
    def Next(self):
        self.track = 1
        self.said("Next")

    @dbus.service.method(PLAYER)
    def Previous(self):
        self.track = 0
        self.said("Previous")


DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
name = dbus.service.BusName("org.mpris.MediaPlayer2.fake", bus)
player = Player(bus, "/org/mpris/MediaPlayer2")
GLib.MainLoop().run()
