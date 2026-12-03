import subprocess
import sys

try:
    from gi.repository import Gio, GLib
except ImportError:
    print("PyGObject is unavailable")
    raise SystemExit(77)

ROOT = "/org/freedesktop/secrets"
COLLECTION = ROOT + "/collection/test"
SESSION = ROOT + "/session/test"

XML = """
<node>
  <interface name="org.freedesktop.Secret.Service">
    <method name="OpenSession">
      <arg type="s" direction="in"/><arg type="v" direction="in"/>
      <arg type="v" direction="out"/><arg type="o" direction="out"/>
    </method>
    <method name="ReadAlias"><arg type="s" direction="in"/><arg type="o" direction="out"/></method>
    <method name="SearchItems">
      <arg type="a{ss}" direction="in"/><arg type="ao" direction="out"/><arg type="ao" direction="out"/>
    </method>
    <method name="Unlock">
      <arg type="ao" direction="in"/><arg type="ao" direction="out"/><arg type="o" direction="out"/>
    </method>
    <method name="GetSecrets">
      <arg type="ao" direction="in"/><arg type="o" direction="in"/>
      <arg type="a{o(oayays)}" direction="out"/>
    </method>
    <property name="Collections" type="ao" access="read"/>
  </interface>
  <interface name="org.freedesktop.Secret.Session"><method name="Close"/></interface>
  <interface name="org.freedesktop.Secret.Collection">
    <method name="CreateItem">
      <arg type="a{sv}" direction="in"/><arg type="(oayays)" direction="in"/><arg type="b" direction="in"/>
      <arg type="o" direction="out"/><arg type="o" direction="out"/>
    </method>
    <property name="Items" type="ao" access="read"/>
    <property name="Locked" type="b" access="read"/>
    <property name="Label" type="s" access="read"/>
    <property name="Created" type="t" access="read"/>
    <property name="Modified" type="t" access="read"/>
  </interface>
  <interface name="org.freedesktop.Secret.Item">
    <method name="GetSecret">
      <arg type="o" direction="in"/><arg type="(oayays)" direction="out"/>
    </method>
    <method name="SetSecret"><arg type="(oayays)" direction="in"/></method>
    <method name="Delete"><arg type="o" direction="out"/></method>
    <property name="Locked" type="b" access="read"/>
    <property name="Attributes" type="a{ss}" access="read"/>
    <property name="Label" type="s" access="read"/>
    <property name="Created" type="t" access="read"/>
    <property name="Modified" type="t" access="read"/>
  </interface>
</node>
"""


class Keyring:
    def __init__(self):
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION)
        self.schema = Gio.DBusNodeInfo.new_for_xml(XML)
        self.items = {}
        self.next_item = 1
        self.failed = False
        self.register(ROOT, "Service")
        self.register(SESSION, "Session")
        self.register(COLLECTION, "Collection")
        self.register(ROOT + "/aliases/default", "Collection")
        result = self.bus.call_sync(
            "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
            GLib.Variant("(su)", ("org.freedesktop.secrets", 4)),
            GLib.VariantType.new("(u)"), Gio.DBusCallFlags.NONE, 1500,
        )
        assert result.unpack() == (1,)

    def register(self, path, kind):
        info = self.schema.lookup_interface(f"org.freedesktop.Secret.{kind}")
        self.bus.register_object(path, info, self.call, self.property, None)

    def property(self, _bus, _sender, path, _iface, name):
        if name == "Collections":
            return GLib.Variant("ao", [COLLECTION])
        if name == "Items":
            return GLib.Variant("ao", list(self.items))
        if name == "Locked":
            return GLib.Variant("b", False)
        if name == "Attributes" and path in self.items:
            return GLib.Variant("a{ss}", self.items[path]["attributes"])
        if name == "Label":
            return GLib.Variant("s", "Disposable test keyring")
        if name in ("Created", "Modified"):
            return GLib.Variant("t", 1)
        return None

    def call(self, _bus, _sender, path, iface, method, args, response):
        try:
            result = self.dispatch(path, method, args.unpack())
            if result is None:
                response.return_dbus_error("org.freedesktop.DBus.Error.NotSupported", "Fixture method")
            else:
                response.return_value(result)
        except Exception:
            self.failed = True
            print(f"Secret Service fixture failed in {iface}.{method}", file=sys.stderr)
            response.return_dbus_error("org.freedesktop.DBus.Error.Failed", "Fixture error")

    def search(self, attributes):
        return [path for path, item in self.items.items()
                if all(item["attributes"].get(key) == value for key, value in attributes.items())]

    def dispatch(self, path, method, args):
        if method == "OpenSession":
            if args[0] == "plain":
                return GLib.Variant("(vo)", (GLib.Variant("s", ""), SESSION))
            return None
        if method == "ReadAlias":
            return GLib.Variant("(o)", (COLLECTION,))
        if method == "SearchItems":
            return GLib.Variant("(aoao)", (self.search(args[0]), []))
        if method == "Unlock":
            return GLib.Variant("(aoo)", (args[0], "/"))
        if method == "Close":
            return GLib.Variant("()", ())
        if method == "CreateItem":
            properties, value, replace = args
            attributes = properties["org.freedesktop.Secret.Item.Attributes"]
            assert value[0] == SESSION
            matches = self.search(attributes) if replace else []
            if matches:
                item_path = matches[0]
            else:
                item_path = f"{COLLECTION}/{self.next_item}"
                self.next_item += 1
                self.register(item_path, "Item")
            self.items[item_path] = {"attributes": attributes, "value": value}
            return GLib.Variant("(oo)", (item_path, "/"))
        if method == "GetSecrets":
            assert args[1] == SESSION
            return GLib.Variant("(a{o(oayays)})", ({item: self.items[item]["value"] for item in args[0]},))
        if method == "GetSecret":
            assert args[0] == SESSION
            return GLib.Variant("((oayays))", (self.items[path]["value"],))
        if method == "SetSecret":
            assert args[0][0] == SESSION
            self.items[path]["value"] = args[0]
            return GLib.Variant("()", ())
        if method == "Delete":
            del self.items[path]
            return GLib.Variant("(o)", ("/",))
        return None


def main(binary):
    keyring = Keyring()
    loop = GLib.MainLoop()
    with subprocess.Popen([binary, "--credential-roundtrip"]) as client:
        def poll():
            if client.poll() is None:
                return GLib.SOURCE_CONTINUE
            loop.quit()
            return GLib.SOURCE_REMOVE

        def deadline():
            if client.poll() is None:
                client.kill()
            loop.quit()
            return GLib.SOURCE_REMOVE

        GLib.timeout_add(35, poll)
        GLib.timeout_add_seconds(8, deadline)
        loop.run()
        if client.wait() != 0 or keyring.failed or len(keyring.items) != 1:
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1]))
