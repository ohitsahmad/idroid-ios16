# /// script
# requires-python = ">=3.11"
# ///
"""Builds the IOKit registry ikernel serves: the device's own DeviceTree (as iBoot hands it
to XNU, placeholders filled with plausible values) in the IODeviceTree plane, and the
IOService plane's services the system looks up (AMFI, IOResources, power, ...).

Output: OSSerializeBinary of a node tree; each node is a dictionary
  {"name": s, "class": s, "chain": [classes, most derived first], "id": n,
   "planes": n (1 IOService, 2 IODeviceTree), "props": {...}, "children": [...]}

usage: uv run tools/gen_registry.py DEVICETREE.dtree OUT.bin
"""
import struct
import sys

# ---- DeviceTree (flattened, as in XNU's pexpert/DeviceTree) -------------------------------


def parse_dt(buf: bytes):
    def node(off):
        nprops, nchildren = struct.unpack_from("<II", buf, off)
        off += 8
        props = {}
        for _ in range(nprops):
            name = buf[off:off + 32].split(b"\0", 1)[0].decode()
            (length,) = struct.unpack_from("<I", buf, off + 32)
            placeholder = bool(length & 0x80000000)
            length &= 0x7FFFFFFF
            value = buf[off + 36:off + 36 + length]
            off += 36 + ((length + 3) & ~3)
            props[name] = (value, placeholder)
        children = []
        for _ in range(nchildren):
            child, off = node(off)
            children.append(child)
        return {"props": props, "children": children}, off

    root, _ = node(0)
    return root


# Values iBoot would fill in from syscfg; anything else left as a placeholder is dropped.
FILLS = {
    "serial-number": b"F2LXJ0NN0D27\0",
    "mlb-serial-number": b"C07D27000000000AB\0",
    "region-info": b"CH/A\0",
    "model-number": b"MPUX3\0",
    "regulatory-model-number": b"A2649\0",
    "config-number": b"\0" * 16,
    "unique-chip-id": struct.pack("<Q", 0x001A2B3C4D5E6F70),
    "chip-id": struct.pack("<I", 0x8110),
    "board-id": struct.pack("<I", 0x0E),
    "mac-address-wifi0": bytes.fromhex("02d27a000001"),
    "mac-address-bluetooth0": bytes.fromhex("02d27a000002"),
    "mac-address-ethernet0": bytes.fromhex("02d27a000003"),
    "local-mac-address": bytes.fromhex("02d27a000001"),
}


# Properties XNU adds to device tree nodes at boot.
ADDED = {
    "sep": {"sepfw-loaded": struct.pack("<I", 1)},
    # iBoot writes the panel's UI scale here (3: @3x, 390 x 844 points on this panel);
    # MobileGestalt's main-screen-scale and with it every UIKit size come from it.
    # The fuse state iBoot reports. The template has zeros; this is a production-fused
    # device that has been demoted (certificate production/secure, effective AP production
    # status 0). It is the closest real state to this environment, where nothing enforces
    # the secure boot chain, and it is the one in which the firmware itself skips
    # activation (mobileactivationd "hactivates"): there is no SEP identity or baseband to
    # activate, and without it SpringBoard treats the device as bricked and stays in Setup.
    "chosen": {"display-scale": struct.pack("<I", 3),
               "certificate-production-status": struct.pack("<I", 1),
               "certificate-security-mode": struct.pack("<I", 1),
               "effective-production-status-ap": struct.pack("<I", 0),
               "effective-production-status-sep": struct.pack("<I", 1),
               "effective-security-mode-ap": struct.pack("<I", 1),
               "effective-security-mode-sep": struct.pack("<I", 1)},
}


# Nodes left out: hardware whose absence the system handles (xART: no gigalocker, no SEP
# object storage).
REMOVED = {"xART"}


def dt_to_nodes(dt, ids):
    out = []

    def conv(n):
        props = {}
        for k, (v, placeholder) in n["props"].items():
            if placeholder:
                if k in FILLS:
                    props[k] = ("data", FILLS[k])
                continue
            props[k] = ("data", v)
        name = n["props"].get("name", (b"device-tree", False))[0].split(b"\0", 1)[0].decode() or "device-tree"
        for k, v in ADDED.get(name, {}).items():
            props[k] = ("data", v)
        compat = n["props"].get("compatible", (b"", False))[0].split(b"\0")[0].decode()
        node = {"name": name, "class": "IOService", "chain": ["IOService", "IORegistryEntry", "OSObject"],
                "planes": 2, "props": props, "id": next(ids),
                "children": [conv(c) for c in n["children"]
                             if c["props"].get("name", (b"", False))[0].split(b"\0", 1)[0].decode() not in REMOVED]}
        if compat:
            node["compatible0"] = compat
        return node

    return conv(dt)


def service(name, cls, chain, props=None, children=None, ids=None, planes=1):
    p = {"IOClass": ("str", cls), "IOProviderClass": ("str", "IOResources"),
         "IOMatchCategory": ("str", cls), "IOUserClientClass": ("str", cls + "UserClient")}
    p.update(props or {})
    return {"name": name, "class": cls, "chain": [cls] + chain, "planes": planes, "props": p,
            "children": children or [], "id": next(ids)}


def build(dt_path):
    import itertools
    ids = itertools.count(0x100000100)
    dt = dt_to_nodes(parse_dt(open(dt_path, "rb").read()), ids)
    base = ["IOService", "IORegistryEntry", "OSObject"]
    # Only services the kernel implements (or that are harmless when present) are published:
    # a published service sends its clients down the hardware path.
    services = [
        service("IOResources", "IOResources", base, {"IOKit": ("bool", True), "IOBSD": ("bool", True),
                                                      "IOConsoleUsers": ("bool", True)}, ids=ids),
        service("AppleMobileFileIntegrity", "AppleMobileFileIntegrity", base, ids=ids),
        service("IOPMrootDomain", "IOPMrootDomain", ["IOService", "IORegistryEntry", "OSObject"],
                {"SleepSupported": ("bool", False), "System Capabilities": ("num", 0x1f)}, ids=ids),
        service("IOCoreSurfaceRoot", "IOSurfaceRoot", base, ids=ids),  # IOSurface matches it by this name
        service("AppleSEPManager", "AppleSEPManager", base, ids=ids),
        service("AppleKeyStore", "AppleKeyStore", base, ids=ids),
        service("IOKitDiagnostics", "IOKitDiagnostics", base, ids=ids),
        service("IOUserServer", "IOUserServer", base, ids=ids),
    ]
    # Storage: the NVMe-backed APFS container and its volumes, as the boot sees them.
    media = ["IOMedia", "IOStorage", "IOService", "IORegistryEntry", "OSObject"]
    apfs_content = "41504653-0000-11AA-AA11-00306543ECAC"

    role_values = {"System": 0x1, "User": 0x2, "Recovery": 0x4, "VM": 0x8, "Preboot": 0x10, "Installer": 0x20,
                   "Data": 0x40, "Baseband": 0x80, "Update": 0xC0, "xART": 0x100, "Hardware": 0x140}

    def volume(bsd, role, name, writable, sealed=False, snapshot=None):
        props = {"BSD Name": ("str", bsd), "RoleValue": ("num", role_values.get(role[0], 0)), "BSD Major": ("num", 1), "BSD Minor": ("num", int(bsd.split("s")[-1]) + 3),
                 "Role": ("array", [("str", r) for r in role]), "FullName": ("str", name),
                 "UUID": ("str", f"D27A{abs(hash(bsd)) % 0xFFFFFFFF:08X}-0000-4000-8000-000000000001"),
                 "Content": ("str", apfs_content), "Writable": ("bool", writable), "Sealed": ("str", "Yes" if sealed else "No"),
                 "Whole": ("bool", False), "Leaf": ("bool", True), "Removable": ("bool", False),
                 "Ejectable": ("bool", False), "Encrypted": ("bool", not sealed), "Size": ("num", 4 << 30),
                 "Preferred Block Size": ("num", 4096), "Open": ("bool", True), "Status": ("str", "Online")}
        kids = []
        if snapshot:
            kids.append({"name": snapshot, "class": "AppleAPFSSnapshot", "chain": ["AppleAPFSSnapshot"] + media,
                         "planes": 1, "id": next(ids), "children": [],
                         "props": {"BSD Name": ("str", bsd + "s1"), "Role": ("array", [("str", r) for r in role]),
                                   "Content": ("str", apfs_content), "Writable": ("bool", False)}})
        return {"name": name, "class": "AppleAPFSVolume", "chain": ["AppleAPFSVolume"] + media, "planes": 1,
                "id": next(ids), "props": props, "children": kids}

    container = {"name": "AppleAPFSContainer", "class": "AppleAPFSContainer",
                 "chain": ["AppleAPFSContainer", "IOStorage", "IOService", "IORegistryEntry", "OSObject"],
                 "planes": 1, "id": next(ids),
                 "props": {"BSD Name": ("str", "disk0s1"), "Content": ("str", "EF57347C-0000-11AA-AA11-00306543ECAC"),
                           "UUID": ("str", "D27A0000-0000-4000-8000-0000000000C0")},
                 "children": [
                     volume("disk0s1s1", ["System"], "System", False, True, "com.apple.os.update-0000000000000000"),
                     volume("disk0s1s2", ["Data"], "Data", True),
                     volume("disk0s1s3", ["Preboot"], "Preboot", True),
                     volume("disk0s1s4", ["VM"], "VM", True),
                     volume("disk0s1s5", ["Update"], "Update", True),
                     volume("disk0s1s6", ["xART"], "xART", True),
                     volume("disk0s1s7", ["Hardware"], "Hardware", True),
                 ]}
    physical = {"name": "APPLE SSD", "class": "IOMedia", "chain": media, "planes": 1, "id": next(ids),
                "props": {"BSD Name": ("str", "disk0"), "Whole": ("bool", True), "Size": ("num", 128 << 30),
                          "BSD Major": ("num", 1), "BSD Minor": ("num", 0), "Preferred Block Size": ("num", 4096),
                          "Content": ("str", "GUID_partition_scheme")},
                "children": [{"name": "Container", "class": "IOMedia", "chain": media, "planes": 1, "id": next(ids),
                              "props": {"BSD Name": ("str", "disk0s1"), "Content": ("str", apfs_content.replace("41504653", "7C3457EF")),
                                        "BSD Major": ("num", 1), "BSD Minor": ("num", 1),
                                        "Preferred Block Size": ("num", 4096),
                                        "Whole": ("bool", False), "Size": ("num", 128 << 30)},
                              "children": [container]}]}
    services.append(physical)

    # Input. Touch: the panel's sensor as a generic HID digitizer (an IOHIDEventService the
    # HID event system in backboardd opens through IOHIDEventServicePlugin). On the phone
    # the sensor is AppleMultitouchSPI, whose frames a user-space plug-in turns into events
    # with firmware and calibration that are not here; a touch screen that reports
    # finished digitizer events is what the host's touches amount to. Buttons: the side
    # and volume buttons, keys of the consumer page.
    hid_chain = ["IOHIDEventDriver", "IOHIDEventService"] + base

    def hid_service(name, product, page, usage, extra):
        props = {"IOClass": ("str", "IOHIDEventDriver"), "IOProviderClass": ("str", "IOHIDInterface"),
                 "IOUserClientClass": ("str", "IOHIDEventServiceUserClient"),
                 "HIDServiceSupport": ("bool", True), "Built-In": ("bool", True),
                 "Transport": ("str", "SPI"), "Product": ("str", product), "Manufacturer": ("str", "Apple Inc."),
                 "VendorID": ("num", 0x05AC), "ProductID": ("num", 0), "LocationID": ("num", 0),
                 "PrimaryUsagePage": ("num", page), "PrimaryUsage": ("num", usage),
                 "DeviceUsagePairs": ("array", [("dict", {"DeviceUsagePage": ("num", page),
                                                         "DeviceUsage": ("num", usage)})]),
                 "ReportInterval": ("num", 8333)}
        props.update(extra)
        return {"name": name, "class": "IOHIDEventDriver", "chain": hid_chain, "planes": 1, "id": next(ids),
                "children": [], "props": props}

    services.append(hid_service("touchscreen", "Touchscreen", 0x0D, 0x04, {"DisplayIntegrated": ("bool", True)}))
    services.append(hid_service("buttons", "Buttons", 0x0C, 0x01, {}))

    # Display: the framebuffer service sits on the DeviceTree's display pipe (disp0), where
    # IOMobileFramebuffer.framework looks for device_type and the panel properties.
    def find(n, name):
        if n["name"] == name:
            return n
        for c in n["children"]:
            r = find(c, name)
            if r:
                return r
        return None

    # One Data volume holds everything here: without the separate User volume (and the
    # sessions restore binds to it) the tree must not announce the split layout, or
    # usermanagerd refuses to boot with no user sessions.
    fs = find(dt, "filesystems")
    if fs:
        fs["props"].pop("e-apfs", None)

    # No Wi-Fi chip is emulated: with the tree's wlan node launchd loads wifid, which then
    # never gets as far as serving its clients, and they wait for it forever. Without the
    # node the job is not loaded and lookups of its services fail at once.
    def drop(n, name):
        n["children"] = [c for c in n["children"] if c["name"] != name]
        for c in n["children"]:
            drop(c, name)
    drop(dt, "wlan")
    # No modem either: without the baseband node launchd loads CommCenter's non-cellular
    # job and the telephony stack answers as on a Wi-Fi-only device, instead of waiting
    # for a baseband that never boots.
    drop(dt, "baseband")

    disp0 = find(dt, "disp0")
    if disp0:
        fb_chain = ["IOMobileFramebufferShim", "IOMobileFramebuffer"] + base
        disp0["children"].append({
            "name": "disp0", "class": "IOMobileFramebufferShim", "chain": fb_chain, "planes": 1, "id": next(ids),
            "children": [],
            "props": {"IOClass": ("str", "IOMobileFramebufferShim"), "IOProviderClass": ("str", "AppleARMIODevice"),
                      "IOUserClientClass": ("str", "IOMobileFramebufferUserClient"),
                      "IOMFBDisplayExternal": ("bool", False)}})

    platform = {"name": "D27AP", "class": "AppleARMPE", "chain": ["AppleARMPE", "IOPlatformExpert", "IOService",
                "IORegistryEntry", "OSObject"], "planes": 1, "id": next(ids),
                "props": {"IOPlatformSerialNumber": ("str", "F2LXJ0NN0D27"),
                          "IOPlatformUUID": ("str", "6B0E3C9A-1D27-4F2A-9C11-D27A00000001"),
                          "model": ("data", b"iPhone14,7\0"), "compatible": ("data", b"D27AP\0iPhone14,7\0AppleARM\0"),
                          "IOPolledInterface": ("str", "")},
                "children": services}
    root = {"name": "Root", "class": "IORegistryEntry", "chain": ["IORegistryEntry", "OSObject"], "planes": 3,
            "id": 0x100000100 - 1, "props": {"IOKitBuildVersion": ("str", "Darwin Kernel Version 27.2.0"),
                                              "OSKernelCPUType": ("u32", 0x0100000C),
                                              "OSKernelCPUSubtype": ("u32", 2),
                                              "IORegistryPlanes": ("dict", {
                                                  "IOService": ("str", "IOService"),
                                                  "IODeviceTree": ("str", "IODeviceTree")})},
            "children": [platform, dt]}
    return root


# ---- OSSerializeBinary ---------------------------------------------------------------------

DICT, ARRAY, NUMBER, SYMBOL, STRING, DATA, BOOL = 0x01000000, 0x02000000, 0x04000000, 0x08000000, 0x09000000, 0x0A000000, 0x0B000000
END = 0x80000000


class Ser:
    def __init__(self):
        self.out = bytearray(b"\xd3\0\0\0")

    def word(self, w):
        self.out += struct.pack("<I", w)

    def bytes_(self, b):
        self.out += b + b"\0" * ((-len(b)) % 4)

    def value(self, v, last):
        kind, x = v
        e = END if last else 0
        if kind == "str":  # OSString: length without the NUL
            b = x.encode()
            self.word(STRING | e | len(b))
            self.bytes_(b)
        elif kind == "data":
            self.word(DATA | e | len(x))
            self.bytes_(x)
        elif kind == "num":
            self.word(NUMBER | e | 64)
            self.out += struct.pack("<Q", x)
        elif kind == "u32":
            self.word(NUMBER | e | 32)
            self.out += struct.pack("<Q", x)
        elif kind == "bool":
            self.word(BOOL | e | (1 if x else 0))
        elif kind == "dict":
            self.word(DICT | e | len(x))
            items = list(x.items())
            for i, (k, val) in enumerate(items):
                kb = k.encode() + b"\0"
                self.word(SYMBOL | len(kb))
                self.bytes_(kb)
                self.value(val, i == len(items) - 1)
        elif kind == "array":
            self.word(ARRAY | e | len(x))
            for i, val in enumerate(x):
                self.value(val, i == len(x) - 1)


def node_value(n):
    d = {"name": ("str", n["name"]), "class": ("str", n["class"]),
         "chain": ("array", [("str", c) for c in n["chain"]]), "id": ("num", n["id"]),
         "planes": ("num", n["planes"]), "props": ("dict", n["props"]),
         "children": ("array", [node_value(c) for c in n["children"]])}
    return ("dict", d)


def main(dt_path, out_path):
    root = build(dt_path)
    s = Ser()
    s.value(node_value(root), True)
    open(out_path, "wb").write(bytes(s.out))

    def count(n):
        return 1 + sum(count(c) for c in n["children"])
    print(f"{out_path}: {count(root)} nodes, {len(s.out)} bytes")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
