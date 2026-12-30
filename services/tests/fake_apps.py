#!/usr/bin/env python3
"""Stand-ins for third-party applications on a private bus: tray <log> | player <name> <log> | owner <bus name>"""
import signal
import sys

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

ITEM = "org.kde.StatusNotifierItem"
MENU = "com.canonical.dbusmenu"
PLAYER = "org.mpris.MediaPlayer2.Player"
PROPS = "org.freedesktop.DBus.Properties"


def log(line):
    with open(LOG, "a") as f:
        f.write(line + "\n")


class Item(dbus.service.Object):
    status = "Active"
    title = "가짜 트레이"

    def props(self):
        # 2x2 ARGB, network byte order: red, green, blue, transparent
        pixels = bytes([255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 0, 0, 0, 0])
        return {
            "Id": "fake", "Title": self.title, "Category": "ApplicationStatus", "Status": self.status,
            "IconName": "", "ItemIsMenu": False, "Menu": dbus.ObjectPath("/Menu"), "WindowId": dbus.Int32(0),
            "IconPixmap": dbus.Array([dbus.Struct((2, 2, dbus.ByteArray(pixels)), signature="iiay")], signature="(iiay)"),
            "ToolTip": dbus.Struct(("", dbus.Array([], signature="(iiay)"), "도구", "<b>설명</b>"), signature="sa(iiay)ss"),
        }

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, _):
        return self.props()

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, _, name):
        return self.props()[name]

    @dbus.service.method(ITEM, in_signature="ii")
    def Activate(self, x, y):
        log(f"Activate {x} {y}")

    @dbus.service.method(ITEM, in_signature="ii")
    def SecondaryActivate(self, x, y):
        log(f"SecondaryActivate {x} {y}")

    @dbus.service.method(ITEM, in_signature="is")
    def Scroll(self, delta, orientation):
        log(f"Scroll {delta} {orientation}")

    @dbus.service.signal(ITEM, signature="s")
    def NewStatus(self, status):
        pass

    @dbus.service.signal(ITEM)
    def NewTitle(self):
        pass


class Menu(dbus.service.Object):
    revision = 1
    checked = 1

    def node(self, ident, props, children=()):
        return dbus.Struct((dbus.Int32(ident), dbus.Dictionary(props, signature="sv"),
                            dbus.Array(children, signature="v")), signature="ia{sv}av")

    @dbus.service.method(MENU, in_signature="iias", out_signature="u(ia{sv}av)")
    def GetLayout(self, parent, depth, names):
        sub = self.node(4, {"label": "더 보기", "children-display": "submenu"},
                        [self.node(5, {"label": "하위", "toggle-type": "radio", "toggle-state": dbus.Int32(1)})])
        root = self.node(0, {"children-display": "submenu"}, [
            self.node(1, {"label": "_열기 A__B"}),
            self.node(2, {"type": "separator"}),
            self.node(3, {"label": "알림", "toggle-type": "checkmark", "toggle-state": dbus.Int32(self.checked)}),
            sub,
            self.node(6, {"label": "종료", "enabled": False}),
            self.node(7, {"label": "숨김", "visible": False}),
        ])
        return dbus.UInt32(self.revision), sub if parent == 4 else root

    @dbus.service.method(MENU, in_signature="i", out_signature="b")
    def AboutToShow(self, ident):
        log(f"AboutToShow {ident}")
        return False

    @dbus.service.method(MENU, in_signature="isvu")
    def Event(self, ident, kind, data, timestamp):
        log(f"Event {ident} {kind}")
        if kind == "clicked" and ident == 3:
            self.checked = 0
            self.revision += 1
            self.LayoutUpdated(self.revision, 0)
        if kind == "clicked" and ident == 1:
            ITEM_OBJECT.status = "NeedsAttention"
            ITEM_OBJECT.title = "바뀐 제목"
            ITEM_OBJECT.NewStatus("NeedsAttention")
            ITEM_OBJECT.NewTitle()

    @dbus.service.signal(MENU, signature="ui")
    def LayoutUpdated(self, revision, parent):
        pass


class Player(dbus.service.Object):
    status = "Paused"
    track = 1

    def props(self, interface):
        if interface == "org.mpris.MediaPlayer2":
            return {"Identity": f"Player {NAME}", "DesktopEntry": NAME, "CanRaise": True}
        return {
            "PlaybackStatus": self.status, "CanPlay": True, "CanPause": True, "CanGoNext": True,
            "CanGoPrevious": False, "CanSeek": True, "Position": dbus.Int64(1500000),
            "Metadata": dbus.Dictionary({
                "mpris:trackid": dbus.ObjectPath(f"/track/{self.track}"), "mpris:length": dbus.Int64(200000000),
                "xesam:title": f"노래 {self.track}", "xesam:artist": dbus.Array(["가수", "B"], signature="s"),
                "mpris:artUrl": "file:///tmp/a%20b.png"}, signature="sv"),
        }

    def announce(self, *names):
        log(f"{NAME} {self.status} {self.track}")
        props = self.props(PLAYER)
        self.PropertiesChanged(PLAYER, {n: props[n] for n in names}, [])

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        return self.props(interface)

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return self.props(interface)[name]

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    @dbus.service.method(PLAYER)
    def PlayPause(self):
        self.status = "Paused" if self.status == "Playing" else "Playing"
        self.announce("PlaybackStatus")

    @dbus.service.method(PLAYER)
    def Next(self):
        self.track += 1
        self.announce("Metadata")

    @dbus.service.method(PLAYER, in_signature="ox")
    def SetPosition(self, track, position):
        log(f"SetPosition {track} {position}")


DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
mode, NAME, LOG = sys.argv[1], sys.argv[2], sys.argv[-1]
if mode == "tray":
    ITEM_OBJECT = Item(bus, "/StatusNotifierItem")
    menu = Menu(bus, "/Menu")

    def register(owner):
        if owner:
            bus.call_async("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher",
                           "RegisterStatusNotifierItem", "s", (bus.get_unique_name(),), None, None)

    bus.watch_name_owner("org.kde.StatusNotifierWatcher", register)
elif mode == "player":
    player = Player(bus, "/org/mpris/MediaPlayer2")
    held = dbus.service.BusName("org.mpris.MediaPlayer2." + NAME, bus)
elif mode == "owner":
    held = dbus.service.BusName(NAME, bus)
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
GLib.MainLoop().run()
