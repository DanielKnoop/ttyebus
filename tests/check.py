"""Statischer ABI- und Gerätebaumvergleich, ohne Modulzugriff."""
from pathlib import Path
import os
import subprocess
import tempfile


def run(*args):
    return subprocess.check_output(args, text=True).strip()


def prop(tree, path, key, kind="s"):
    return run("fdtget", "-t", kind, tree, path, key)


def validate(tree, base):
    assert "raspberrypi,model-zero-w" in prop(tree, "/", "compatible").split()
    uart = prop(tree, "/aliases", "uart0")
    aux = prop(tree, "/aliases", "uart1")
    assert uart == prop(tree, "/aliases", "serial0")
    assert prop(tree, uart, "compatible") == "ebus,ttyebus-zero-w"
    assert prop(tree, uart, "status") == "okay"
    assert prop(tree, aux, "status") == "disabled"
    assert prop(tree, uart + "/bluetooth", "status") == "disabled"
    assert prop(tree, uart, "clock-names") == "uartclk apb_pclk"
    for field in ("reg", "interrupts", "clocks"):
        assert prop(tree, uart, field, "x") == prop(base, uart, field, "x")
    pins = prop(tree, "/__symbols__", "ebus_pins")
    assert prop(tree, pins, "phandle", "u") == prop(tree, uart, "pinctrl-0", "u")
    assert prop(tree, pins, "brcm,pins", "u") == "14 15"
    assert prop(tree, pins, "brcm,function", "u") == "4"
    assert prop(tree, pins, "brcm,pull", "u") == "0 2"


if not __debug__:
    raise RuntimeError("Tests benötigen aktive Assertions")
dtb = Path(os.environ["DTBDIR"])
base = dtb / "bcm2708-rpi-zero-w.dtb"
with tempfile.TemporaryDirectory() as work:
    tree = Path(work) / "zero.dtb"
    for variant in ["disable-bt", "miniuart-bt", None]:
        before = [dtb / "overlays" / (variant + ".dtbo")] if variant else []
        run("fdtoverlay", "-i", base, "-o", tree, *before, "ttyebus-zero-w.dtbo")
        if variant == "disable-bt":
            validate(tree, base)
        else:
            try:
                validate(tree, base)
            except AssertionError:
                continue
            raise AssertionError("Ungültige Bluetooth-Belegung akzeptiert")
print("Gerätebaum OK, inklusive zweier negativer Kontrollfälle")

module = "./ttyebus.ko"
expected = "6.18.65+rpt-rpi-v6 mod_unload modversions ARMv6 p2v8"
assert run("modinfo", "-F", "vermagic", module) == expected
assert "of:N*T*Cebus,ttyebus-zero-w" in run("modinfo", "-F", "alias", module).splitlines()
assert Path(module).read_bytes()[:6] == b"\x7fELF\x01\x01"
exports = {}
for line in (Path(os.environ["KDIR"]) / "Module.symvers").read_text().splitlines():
    crc, name, *_ = line.split()
    exports[name] = int(crc, 16)
versions = {}
for line in run("modprobe", "--show-modversions", module).splitlines():
    crc, name = line.split()
    versions[name] = int(crc, 16)
assert {"module_layout", "platform_get_irq", "misc_register"} <= versions.keys()
for name, crc in versions.items():
    assert exports[name] == crc, name
print(f"ABI OK: {expected}, {len(versions)} Symbolversionen stimmen überein")
