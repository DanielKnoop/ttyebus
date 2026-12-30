#!/usr/bin/env python3
"""Interaktiver APT-Installer für ttyebus auf dem Raspberry Pi Zero W."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile
import urllib.request

BASE = "https://danielknoop.github.io/apt/"
KEY = Path("/etc/apt/keyrings/danielknoop.gpg")
SOURCE = Path("/etc/apt/sources.list.d/danielknoop.sources")
OLD_SOURCE = Path("/etc/apt/sources.list.d/ttyebus.sources")
CONFIG = Path("/boot/firmware/config.txt")
CMDLINE = CONFIG.with_name("cmdline.txt")
OVERLAY = CONFIG.parent / "overlays/ttyebus-zero-w.dtbo"
DTBO = Path("/usr/share/ttyebus-dkms/ttyebus-zero-w.dtbo")
DEFAULT = Path("/etc/default/ebusd")
MODEL = Path("/proc/device-tree/model")
FILES = {
    KEY: "19a2c721522dfd4e841f5c62411c0b5df42459050d5487d06eb8cefb975bc9ea",
    SOURCE: "eb16c2a034320bb639728b51e67f4762d82558c5107183514794e5800ddab27c",
}


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def confirm(question):
    return input(question + " [j/N] ").strip().lower() in ("j", "ja")


def plan(config, cmdline, defaults):
    require(not re.search(r"\b(?:earlycon\b|console=(serial\d+|ttyAMA\d+|ttyS\d+)\b)", cmdline),
            "Serielle Konsole aktiv. Bitte zuerst manuell abschalten.")
    lines = [s.partition("#")[0].strip().lower() for s in config.splitlines()]
    require(not any(re.match(r"include\s|(?:cmdline|os_prefix|overlay_prefix)\s*=|gpio\s*=", s)
                    for s in lines), "Sonderkonfiguration bitte manuell prüfen.")
    compact = [re.sub(r"\s", "", s) for s in lines]
    desired = ["dtoverlay=disable-bt", "dtoverlay=ttyebus-zero-w"]
    uart = [s for s in compact if s.startswith("enable_uart=")]
    overlays = [s for s in compact if s.startswith("dtoverlay=")
                and any(k in s for k in ("uart", "bt", "ttyebus"))]
    require(uart in ([], ["enable_uart=1"]) and overlays in ([], desired),
            "Abweichende UART- oder Bluetooth-Einstellungen bitte manuell prüfen.")
    for item in uart + overlays:
        sections = [v for v in compact[:compact.index(item)] if v.startswith("[")]
        require(not sections or sections[-1] == "[all]", "Bedingte UART-Konfiguration manuell prüfen.")
    if not overlays:
        extra = [] if uart else ["enable_uart=1"]
        config = config.rstrip("\n") + "\n\n[all]\n" + "\n".join(extra + desired) + "\n"
    else:
        require(uart and compact.index(desired[0]) < compact.index(desired[1]),
                "Bestehende UART-Konfiguration prüfen.")
    options = [line for line in defaults.splitlines() if line.startswith("EBUSD_OPTS=")]
    require(len(options) == 1 and options[0].count("--device=") == 1
            and not re.search(r"\s-d(?:\s|/)", options[0]),
            "Eindeutige EBUSD_OPTS in /etc/default/ebusd erforderlich.")
    updated, count = re.subn(
        r"""(?m)^(EBUSD_OPTS=[^\n]*?)(?<=[\s"'])--device=/dev/(?:serial0|ttyS0|ttyAMA0|ttyebus)(?=[\s"']|$)""",
        r"\1--device=/dev/ttyebus", defaults)
    require(count == 1, "Geräteparameter in EBUSD_OPTS bitte manuell prüfen.")
    return config, updated


def replace(path, data):
    require(not path.is_symlink(), f"Symlink bitte manuell prüfen: {path}")
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
        temp = Path(f.name)
        try:
            if path.exists() and path != CONFIG and path != OVERLAY:
                stat = path.stat()
                os.fchown(f.fileno(), stat.st_uid, stat.st_gid)
                os.fchmod(f.fileno(), stat.st_mode & 0o777)
            elif path != CONFIG and path != OVERLAY:
                os.fchmod(f.fileno(), 0o644)
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
            os.replace(temp, path)
        finally:
            temp.unlink(missing_ok=True)


def apply(changes, extra=()):
    changes = {p: d for p, d in changes.items() if not p.exists() or p.read_bytes() != d}
    if not changes and not extra:
        return
    backup = Path(tempfile.mkdtemp(prefix="ttyebus-", dir="/root"))
    print("Sicherung:", backup, flush=True)
    saved = []
    for path in dict.fromkeys([*changes, *extra]):
        require(not path.is_symlink(), f"Symlink bitte manuell prüfen: {path}")
        if path.exists():
            shutil.copy2(path, backup / path.name)
        else:
            (backup / (path.name + ".neu")).touch()
    try:
        for path, data in changes.items():
            replace(path, data)
            saved.append(path)
    except BaseException:
        for path in reversed(saved):
            old = backup / path.name
            if old.exists():
                replace(path, old.read_bytes())
            else:
                path.unlink(missing_ok=True)
        raise


def install():
    files = {}
    for path, digest in FILES.items():
        with urllib.request.urlopen(BASE + path.name, timeout=30) as response:
            data = response.read(65536)
        require(hashlib.sha256(data).hexdigest() == digest, f"Prüfsumme falsch: {path.name}")
        files[path] = data
    files[Path("/etc/apt/preferences.d/ttyebus")] = (
        b'Package: ttyebus-dkms\nPin: origin "danielknoop.github.io"\nPin-Priority: 500\n\n'
        b'Package: *\nPin: origin "danielknoop.github.io"\nPin-Priority: -1\n')
    apply(files)
    subprocess.run(["apt-get", "update", "--error-on=any"], check=True)
    subprocess.run(["apt-get", "--no-remove", "install", "ttyebus"], check=True)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="nur lokale Konfiguration prüfen")
    args = parser.parse_args()
    require(os.geteuid() == 0, "Bitte mit sudo ausführen.")
    require(MODEL.read_bytes().startswith(b"Raspberry Pi Zero W Rev ")
            and platform.release().endswith("rpi-v6")
            and output("dpkg", "--print-architecture") == "armhf"
            and Path("/etc/debian_version").read_text().startswith("13"),
            "Erfordert Zero W, Raspberry Pi OS 13 armhf und rpi-v6.")
    module = subprocess.run(["modinfo", "-n", "ttyebus"], capture_output=True, text=True)
    require((module.returncode != 0 and not list(Path("/lib/modules").glob("*/extra/ttyebus.ko*")))
            or "/updates/dkms/" in module.stdout,
            "Manuelles Modul vorhanden. Bitte zuerst die README beachten.")
    if not args.check:
        require(not OLD_SOURCE.exists(),
                f"Alte Paketquelle {OLD_SOURCE} zuerst entfernen, siehe README.")
        require(confirm("Signierte Testquelle einrichten und ttyebus installieren?"), "Abbruch.")
        install()
    require("/updates/dkms/" in output("modinfo", "-n", "ttyebus"),
            "DKMS-Modul für den laufenden Kernel fehlt.")
    require(": installed" in output("dkms", "status", "-m", "ttyebus", "-k", platform.release()),
            "DKMS-Status prüfen.")
    print("Paket geprüft. Aktivierung benötigt GPIO14/15 und schaltet internes Bluetooth ab.")
    if not args.check and not confirm("Aktivierung für ebusd vorbereiten?"):
        return
    require(CONFIG.is_file() and CMDLINE.is_file() and DEFAULT.is_file() and DTBO.is_file(),
            "Bootdateien, Overlay oder /etc/default/ebusd fehlen. Bitte README beachten.")
    config, defaults = plan(CONFIG.read_text(), CMDLINE.read_text(), DEFAULT.read_text())
    for name in ("ttyAMA0", "ttyS0", "serial0"):
        require(subprocess.run(["systemctl", "is-active", "--quiet",
                                f"serial-getty@{name}.service"]).returncode == 3,
                "Seriellen Login zuerst abschalten oder manuell prüfen.")
    hci = output("systemctl", "show", "-p", "LoadState", "--value", "hciuart.service")
    require(hci in ("loaded", "not-found", "masked"), "hciuart.service manuell prüfen.")
    changes = {OVERLAY: DTBO.read_bytes(), DEFAULT: defaults.encode(), CONFIG: config.encode()}
    changes = {p: d for p, d in changes.items() if not p.exists() or p.read_bytes() != d}
    disable = hci == "loaded" and any(subprocess.run(
        ["systemctl", query, "--quiet", "hciuart.service"]).returncode == 0
        for query in ("is-enabled", "is-active"))
    if not changes and not disable:
        print("Overlay und ebusd sind bereits eingerichtet.")
        return
    print("Geplant: disable-bt, ttyebus-zero-w, ebusd mit /dev/ttyebus.")
    for path in changes:
        print("Datei:", path)
    if disable:
        print("hciuart.service deaktivieren und stoppen.")
    if args.check or not confirm("GPIO14/15 frei, Rückweg gesichert und Bluetooth entbehrlich? Änderungen anwenden?"):
        return
    require(os.path.ismount(CONFIG.parent), "Bootpartition ist nicht eingehängt.")
    apply(changes, (OVERLAY, CONFIG, CMDLINE, DEFAULT))
    if disable:
        subprocess.run(["systemctl", "disable", "--now", "hciuart.service"], check=True)
    os.sync()
    print("Neustart erforderlich. Danach Treiber und ebusd gemäß README prüfen.")
    if confirm("Pi jetzt neu starten? eBUS-Daten fallen kurz aus."):
        subprocess.run(["systemctl", "reboot"], check=True)


if __name__ == "__main__":
    main()
