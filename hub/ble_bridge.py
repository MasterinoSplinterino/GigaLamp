import json
import os
import signal
import sys
import urllib.request

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

from ble_protocol import compact_status, parse_command

SERVICE_UUID = "6c616d70-7603-4000-8000-000000000001"
COMMAND_UUID = "6c616d70-7603-4000-8000-000000000002"
STATUS_UUID = "6c616d70-7603-4000-8000-000000000003"
DBUS_PROPERTIES = "org.freedesktop.DBus.Properties"
GATT_SERVICE = "org.bluez.GattService1"
GATT_CHARACTERISTIC = "org.bluez.GattCharacteristic1"
ADVERTISEMENT = "org.bluez.LEAdvertisement1"


class HubClient:
    def __init__(self):
        self.base = "http://127.0.0.1:" + os.environ.get("LAMP_HUB_PORT", "8766")
        config = os.environ.get("LAMP_HUB_CONFIG", os.path.expanduser("~/.config/lamp-v3"))
        with open(os.path.join(config, "hub-token"), encoding="utf-8") as token_file:
            self.token = token_file.read().strip()

    def status(self):
        with urllib.request.urlopen(self.base + "/api/status", timeout=1) as response:
            return json.load(response)

    def command(self, command):
        request = urllib.request.Request(
            self.base + "/api/command",
            data=command.encode("utf-8"),
            headers={"X-Lamp-Panel": "1"},
            method="POST",
        )
        with urllib.request.urlopen(request, timeout=2) as response:
            return json.load(response)


class Service(dbus.service.Object):
    def __init__(self, bus, path):
        self.path = path
        super().__init__(bus, path)
        self.characteristics = []

    @dbus.service.method(DBUS_PROPERTIES, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return self.get_properties()[interface][name]

    @dbus.service.method(DBUS_PROPERTIES, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        if interface != GATT_SERVICE:
            raise dbus.DBusException("Unknown interface", name="org.bluez.Error.InvalidArguments")
        return self.get_properties()[interface]

    def get_properties(self):
        return {GATT_SERVICE: {"UUID": SERVICE_UUID, "Primary": True}}


class Characteristic(dbus.service.Object):
    def __init__(self, bus, path, uuid, flags, service):
        self.path = path
        super().__init__(bus, path)
        self.uuid = uuid
        self.flags = flags
        self.service = service
        self.value = b"{}"
        service.characteristics.append(self)

    @dbus.service.method(DBUS_PROPERTIES, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return self.get_properties()[interface][name]

    @dbus.service.method(DBUS_PROPERTIES, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        if interface != GATT_CHARACTERISTIC:
            raise dbus.DBusException("Unknown interface", name="org.bluez.Error.InvalidArguments")
        return self.get_properties()[interface]

    def get_properties(self):
        return {GATT_CHARACTERISTIC: {
            "UUID": self.uuid,
            "Service": dbus.ObjectPath(self.service.path),
            "Flags": self.flags,
            "Value": dbus.Array(self.value, signature="y"),
        }}

    @dbus.service.method(GATT_CHARACTERISTIC, in_signature="a{sv}", out_signature="ay")
    def ReadValue(self, options):
        offset = int(options.get("offset", 0))
        return dbus.Array(self.value[offset:], signature="y")

    @dbus.service.signal(DBUS_PROPERTIES, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    def set_value(self, value):
        if value == self.value:
            return
        self.value = value
        self.PropertiesChanged(GATT_CHARACTERISTIC, {"Value": dbus.Array(value, signature="y")}, [])


class CommandCharacteristic(Characteristic):
    def __init__(self, bus, path, service, hub):
        super().__init__(bus, path, COMMAND_UUID, ["write"], service)
        self.hub = hub
        self.status_characteristic = None

    @dbus.service.method(GATT_CHARACTERISTIC, in_signature="aya{sv}")
    def WriteValue(self, value, options):
        if int(options.get("offset", 0)) != 0:
            raise dbus.DBusException("Writes must start at zero", name="org.bluez.Error.InvalidValueLength")
        command = parse_command(bytes(value), self.hub.token)
        if command is None:
            raise dbus.DBusException("Invalid token or command", name="org.bluez.Error.NotAuthorized")
        try:
            self.hub.command(command)
            if self.status_characteristic:
                self.status_characteristic.refresh()
        except Exception as error:
            raise dbus.DBusException(str(error), name="org.bluez.Error.Failed")


class StatusCharacteristic(Characteristic):
    def __init__(self, bus, path, service, hub):
        super().__init__(bus, path, STATUS_UUID, ["read", "notify"], service)
        self.hub = hub
        self.notifying = False

    @dbus.service.method(GATT_CHARACTERISTIC)
    def StartNotify(self):
        self.notifying = True
        self.refresh()

    @dbus.service.method(GATT_CHARACTERISTIC)
    def StopNotify(self):
        self.notifying = False

    def refresh(self):
        try:
            status = compact_status(self.hub.status())
        except Exception:
            status = {"h": False}
        value = json.dumps(status, separators=(",", ":")).encode("utf-8")
        if self.notifying:
            self.set_value(value)
        else:
            self.value = value
        return True


class Application(dbus.service.Object):
    def __init__(self, bus, service):
        self.path = "/com/lampv3"
        super().__init__(bus, self.path)
        self.service = service

    @dbus.service.method("org.freedesktop.DBus.ObjectManager", out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        objects = {self.service.path: self.service.get_properties()}
        for characteristic in self.service.characteristics:
            objects[characteristic.path] = characteristic.get_properties()
        return objects


class Advertisement(dbus.service.Object):
    def __init__(self, bus, path):
        self.path = path
        super().__init__(bus, path)

    @dbus.service.method(DBUS_PROPERTIES, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return self.GetAll(interface)[name]

    @dbus.service.method(DBUS_PROPERTIES, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        if interface != ADVERTISEMENT:
            raise dbus.DBusException("Unknown interface", name="org.bluez.Error.InvalidArguments")
        return {
            "Type": "peripheral",
            "ServiceUUIDs": dbus.Array([SERVICE_UUID], signature="s"),
            "LocalName": "Lamp v3 Hub",
        }

    @dbus.service.method(ADVERTISEMENT)
    def Release(self):
        pass


def find_adapter(bus):
    manager = dbus.Interface(bus.get_object("org.bluez", "/"), "org.freedesktop.DBus.ObjectManager")
    for path, interfaces in manager.GetManagedObjects().items():
        if "org.bluez.LEAdvertisingManager1" in interfaces and "org.bluez.GattManager1" in interfaces:
            return path
    raise RuntimeError("No Bluetooth LE adapter found")


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    adapter_path = find_adapter(bus)
    properties = dbus.Interface(bus.get_object("org.bluez", adapter_path), DBUS_PROPERTIES)
    properties.Set("org.bluez.Adapter1", "Powered", True)

    hub = HubClient()
    service = Service(bus, "/com/lampv3/service0")
    status = StatusCharacteristic(bus, "/com/lampv3/service0/status", service, hub)
    command = CommandCharacteristic(bus, "/com/lampv3/service0/command", service, hub)
    command.status_characteristic = status
    application = Application(bus, service)
    advertisement = Advertisement(bus, "/com/lampv3/advertisement0")

    loop = GLib.MainLoop()
    gatt_manager = dbus.Interface(bus.get_object("org.bluez", adapter_path), "org.bluez.GattManager1")
    advertising_manager = dbus.Interface(bus.get_object("org.bluez", adapter_path), "org.bluez.LEAdvertisingManager1")

    def registration_failed(error):
        print("Bluetooth registration failed: " + str(error), file=sys.stderr, flush=True)
        loop.quit()

    def advertisement_registered():
        print("Bluetooth hub remote ready", file=sys.stderr, flush=True)

    def application_registered():
        advertising_manager.RegisterAdvertisement(
            advertisement.path, {}, signature="oa{sv}",
            reply_handler=advertisement_registered, error_handler=registration_failed,
        )

    gatt_manager.RegisterApplication(
        application.path, {}, signature="oa{sv}",
        reply_handler=application_registered, error_handler=registration_failed,
    )
    GLib.timeout_add_seconds(1, status.refresh)
    signal.signal(signal.SIGTERM, lambda *_: loop.quit())
    signal.signal(signal.SIGINT, lambda *_: loop.quit())
    loop.run()


if __name__ == "__main__":
    main()
