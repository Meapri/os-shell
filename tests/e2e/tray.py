#!/usr/bin/env python3
"""A tray application on a private bus: tray.py ICON TITLE LOG"""
import sys
import dbus, dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
ICON, TITLE, LOG = sys.argv[1:4]
ITEM, MENU, PROPS = "org.kde.StatusNotifierItem", "com.canonical.dbusmenu", "org.freedesktop.DBus.Properties"
def log(line):
    with open(LOG, "a") as f: f.write(line + "\n")
class Item(dbus.service.Object):
    def props(self):
        return {"Id": ICON, "Title": TITLE, "Category": "ApplicationStatus", "Status": "Active", "IconName": ICON,
                "ItemIsMenu": False, "Menu": dbus.ObjectPath("/Menu"), "WindowId": dbus.Int32(0),
                "ToolTip": dbus.Struct(("", dbus.Array([], signature="(iiay)"), TITLE, ""), signature="sa(iiay)ss")}
    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, _): return self.props()
    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, _, name): return self.props()[name]
    @dbus.service.method(ITEM, in_signature="ii")
    def Activate(self, x, y): log(f"Activate {x} {y}")
    @dbus.service.method(ITEM, in_signature="ii")
    def SecondaryActivate(self, x, y): log(f"SecondaryActivate {x} {y}")
    @dbus.service.method(ITEM, in_signature="is")
    def Scroll(self, delta, orientation): log(f"Scroll {delta} {orientation}")
class Menu(dbus.service.Object):
    revision, sync = 1, 1
    def node(self, ident, props, children=()):
        return dbus.Struct((dbus.Int32(ident), dbus.Dictionary(props, signature="sv"), dbus.Array(children, signature="v")), signature="ia{sv}av")
    @dbus.service.method(MENU, in_signature="iias", out_signature="u(ia{sv}av)")
    def GetLayout(self, parent, depth, names):
        quality = self.node(5, {"label": "동기화 품질", "children-display": "submenu"}, [
            self.node(51, {"label": "원본", "toggle-type": "radio", "toggle-state": dbus.Int32(1)}),
            self.node(52, {"label": "압축", "toggle-type": "radio", "toggle-state": dbus.Int32(0)})])
        root = self.node(0, {"children-display": "submenu"}, [
            self.node(1, {"label": f"_{TITLE} 열기", "icon-name": ICON}),
            self.node(2, {"label": "최근 파일 보기", "icon-name": "document-open-recent"}),
            self.node(3, {"type": "separator"}),
            self.node(4, {"label": "자동 동기화", "toggle-type": "checkmark", "toggle-state": dbus.Int32(self.sync)}),
            quality,
            self.node(6, {"label": "알림 일시 중지", "enabled": False}),
            self.node(7, {"type": "separator"}),
            self.node(8, {"label": "환경설정…", "icon-name": "preferences-system"}),
            self.node(9, {"label": "종료", "icon-name": "application-exit"})])
        return dbus.UInt32(self.revision), quality if parent == 5 else root
    @dbus.service.method(MENU, in_signature="i", out_signature="b")
    def AboutToShow(self, ident): return False
    @dbus.service.method(MENU, in_signature="isvu")
    def Event(self, ident, kind, data, timestamp):
        log(f"Event {ident} {kind}")
        if kind == "clicked" and ident == 4:
            self.sync = 1 - self.sync; self.revision += 1; self.LayoutUpdated(self.revision, 0)
    @dbus.service.signal(MENU, signature="ui")
    def LayoutUpdated(self, revision, parent): pass
DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
item, menu = Item(bus, "/StatusNotifierItem"), Menu(bus, "/Menu")
def register(owner):
    if owner:
        bus.call_async("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher",
                       "RegisterStatusNotifierItem", "s", (bus.get_unique_name(),), None, None)
bus.watch_name_owner("org.kde.StatusNotifierWatcher", register)
GLib.MainLoop().run()
