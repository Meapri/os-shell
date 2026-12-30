#!/usr/bin/env python3
"""BlueZ and power-profiles-daemon on a private system bus, with two devices and three profiles."""
import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

PROPS = "org.freedesktop.DBus.Properties"
PROFILES = "org.freedesktop.UPower.PowerProfiles"


class Bluez(dbus.service.Object):
    @dbus.service.method("org.freedesktop.DBus.ObjectManager", out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        def device(address, name, icon, connected):
            return dbus.Dictionary({"Address": address, "Alias": name, "Icon": icon, "Connected": connected, "Paired": True},
                                   signature="sv")
        return {
            "/org/bluez/hci0": {"org.bluez.Adapter1": dbus.Dictionary({"Powered": True}, signature="sv")},
            "/org/bluez/hci0/dev_1": {
                "org.bluez.Device1": device("AA:BB:CC:00:00:01", "버즈 프로", "audio-headset", True),
                "org.bluez.Battery1": dbus.Dictionary({"Percentage": dbus.Byte(80)}, signature="sv")},
            "/org/bluez/hci0/dev_2": {"org.bluez.Device1": device("AA:BB:CC:00:00:02", "Pulsar Mouse", "input-mouse", False)},
        }


class Profiles(dbus.service.Object):
    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, _):
        names = ["power-saver", "balanced", "performance"]
        return {"ActiveProfile": "balanced",
                "Profiles": dbus.Array([dbus.Dictionary({"Profile": n}, signature="sv") for n in names], signature="a{sv}")}


DBusGMainLoop(set_as_default=True)
bus = dbus.SystemBus()
held = [dbus.service.BusName("org.bluez", bus), dbus.service.BusName(PROFILES, bus)]
objects = [Bluez(bus, "/"), Profiles(bus, "/org/freedesktop/UPower/PowerProfiles")]
GLib.MainLoop().run()
