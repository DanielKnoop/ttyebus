# ttyebus 2.0-dev für den Raspberry Pi Zero W

> **Entwicklungszweig.** Der neue Telegrammtreiber liegt unter [gpio/](gpio/README.md). Der übrige Inhalt entspricht `master`.

Entwicklungszweig von [eBUS/ttyebus 1.8](https://github.com/eBUS/ttyebus/tree/3212dcf9c1fe100fef90047e9e13aaecfddf64e2) für ebusd 26.1 im direkten seriellen Betrieb. Der ursprüngliche Quellstand von Galileo53 bleibt in Git erhalten. Lizenz GPL-3.0-or-later.

**Experimenteller Treiber für den Zero W, Stand 23.12.2026.** Auf einer einzelnen Anlage mit Raspberry Pi OS und Kernel 6.18.65+rpt-rpi-v6 getestet. Noch kein Nachweis für Dauerbetrieb, weitere Boards oder Kernel. Der Build ändert keine Bootdateien. Die alten Installationsziele sind entfernt.

## Passender eBUS-Adapter

**Dieser Treiber ist für Adapter ohne eigenen Mikrocontroller gedacht**, die nur die Signale zwischen eBUS und UART umsetzen, etwa den [eBUS-Adapter v2.x](https://adapter.ebusd.eu/). Das Timing auf dem Bus muss dann der Raspberry Pi liefern. Getestet ist ein älterer v2.x mit bedrahteten Bauteilen, direkt auf den Pi gesteckt.

| | Adapter v2.x | Adapter v3.x |
|---|---|---|
| Mikrocontroller (PIC) | nein | ja |
| Woran erkennbar | am getesteten Adapter drei LEDs (grün, rot, gelb), keine USB-Buchse | v3.1 mit vier LEDs (zusätzlich blau) und USB-Buchse |
| Sendestart auf dem Bus | Raspberry Pi | Adapter, im Enhanced-Modus |
| Schnittstelle in ebusd | `--device=/dev/ttyebus` | `-d ens:/dev/ttyAMA0 --latency=50` |
| ttyebus | geeignet | nicht verwenden |

Für den v3.1 gilt die [Anleitung des Herstellers](https://adapter.ebusd.eu/v31/raspberrypi.html). Sie verlangt, ttyebus vollständig zu entfernen, weil der Treiber das Enhanced-Protokoll nicht beherrscht. Umgekehrt funktionieren `ens:` und `enh:` an einem v2.x nicht, weil dort der Mikrocontroller fehlt.

Die serielle Anmeldekonsole muss bei beiden Adaptern abgeschaltet sein. Sonst sendet sie unkontrolliert auf den eBUS.

## Hardwaretest

Mit deaktiviertem Bluetooth, PL011 und dem Overlay dieses Forks gelang ein kontrollierter Start. ebusd lud die drei Gerätekonfigurationen. Im sechsminütigen Messfenster waren alle 60 regulären Abfragen erfolgreich. Die verkürzte Gegenprobe mit demselben PL011 und dem Standardtreiber hatte 13 Timeouts bei 17 WTC-Abfragen. Nur die WTC-Konfiguration war in dieser Gegenprobe geladen. Die minimale Symbol-Latenz von ebusd betrug 4 ms mit ttyebus und 17 ms mit dem Standardtreiber.

Beim ersten separaten Empfangstest direkt nach dem Öffnen erschien einmal POLLERR. Nach erneutem Öffnen und Leeren des Eingangspuffers lief der Empfang. Die Ursache ist offen. Alle sechs getesteten Schreibvorgänge am Raumgerät und ihre Rückstellungen wurden quittiert und zurückgelesen. Ein Auftrag benötigte eine automatische Wiederholung. Keine allgemeine Aussage über die Fehlerfreiheit anderer Anlagen.

## Schnellinstallation mit wget

Für Raspberry Pi Zero W mit Raspberry Pi OS 13 (Trixie, armhf), v6-Kernel und einem eBUS-Adapter an GPIO14/15. Du kannst die [Installation auch vollständig von Hand durchführen](#installation-über-apt).

**Vor der Aktivierung beachten:** Der PL011 wird für den eBUS benötigt. Die Umstellung deaktiviert das interne Bluetooth über `disable-bt`. Falls du Bluetooth brauchst, installiere nur das Paket. Prüfe vorab die serielle Konsole und die Pinbelegung. Sichere die Bootpartition und halte einen Rückweg über WLAN oder die SD-Karte bereit.

Das folgende Beispiel lädt eine festgelegte Version des [Installers](install.py), prüft die SHA-256-Summe und startet ihn mit Python 3. Es benötigt `wget`, `ca-certificates`, `python3` und `sudo`.

```sh
(
  set -eu
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  cd "$tmp"
  wget -O install.py https://raw.githubusercontent.com/DanielKnoop/ttyebus/70c7a203547debbf60e5c331921ba11b1aba2ec4/install.py
  echo '858edbf17353d0cb2347d3c6843ad2eb9ab650275a12a0c2019fb4e603d3fd94  install.py' | sha256sum -c -
  sudo python3 -I install.py
)
```

1. **Paket installieren.** Nach Bestätigung prüft das Skript Schlüssel und Quelle, begrenzt die Paketpriorität für diesen Host auf `ttyebus-dkms` und installiert über den Kurznamen `ttyebus`. Ein vorhandenes manuelles Modul vorher wie unten beschrieben sichern. DKMS kann für mehrere Kernel einige Minuten benötigen.
2. **Optional aktivieren.** Das Skript setzt ein vorhandenes ebusd mit eindeutigem `--device=` in `/etc/default/ebusd` voraus. Es prüft die UART-Konfiguration und nennt die betroffenen Dateien. Erst nach Bestätigung sichert es die Dateien unter `/root/ttyebus-…`, kopiert das Overlay, richtet `disable-bt` vor `ttyebus-zero-w` ein, stellt ebusd auf `/dev/ttyebus` und deaktiviert gegebenenfalls `hciuart.service`. Bei Konflikten wie einer seriellen Konsole die [manuelle Anleitung](#3-pl011-und-ebusd-einrichten) beachten.
3. **Neustart bestätigen** oder später selbst ausführen. Anschließend [Modul und Gerätestatus prüfen](#4-nach-dem-neustart-kontrollieren). Für eine reine Bestandsprüfung nach der Installation die letzte Zeile im Block durch `sudo python3 -I install.py --check` ersetzen.

Die Sicherungsverzeichnisse sind nur für root zugänglich. Eine Datei mit Endung `.neu` kennzeichnet einen zuvor fehlenden Eintrag. Beim Rückbau die gesicherten Dateien an ihre ursprünglichen Orte zurückkopieren und neu angelegte Einträge nach Prüfung entfernen. Einen zuvor aktiven Bluetooth-Dienst nach Rückkehr zur alten Bootkonfiguration wieder aktivieren.

## Installation über APT

Für den **Raspberry Pi Zero W mit Raspberry Pi OS 13 (Trixie, armhf) und rpi-v6-Kernel** liegt das Paket in der gemeinsamen signierten [Paketquelle](https://danielknoop.github.io/apt/) ([Projekt](https://github.com/DanielKnoop/apt)). Der Kurzname `ttyebus` installiert ab Version `2.0~dev2` das Debian-Paket `ttyebus-dkms`. APT zieht DKMS und die v6-Kernelheader als Abhängigkeiten nach.

**Bluetooth wird bei der Aktivierung abgeschaltet.** Der Zero W benötigt `dtoverlay=disable-bt`, damit der PL011 für den eBUS-Adapter an GPIO14/15 frei wird. Wer das interne Bluetooth benötigt, sollte diese Konfiguration nicht aktivieren.

Vor der Installation mit `modinfo -n ttyebus` prüfen, ob schon ein Modul vorhanden ist. Bei einer manuellen Installation unter `extra/` zuerst die bisherige Moduldatei sichern und aus dem Modulsuchpfad nehmen, dann `sudo depmod -a` ausführen. Ein gleichnamiges manuelles Modul kann die DKMS-Installation blockieren. Bei einer Erstinstallation ist die Meldung über ein fehlendes Modul normal.

### 1. Schlüssel prüfen und Paketquelle hinzufügen

Der folgende Block benötigt `curl` und `ca-certificates`. Er prüft Schlüssel und Quelldatei vor der Installation. Die Quelle verwendet `Signed-By` mit einem eigenen Schlüsselbund. Bei einer abweichenden Prüfsumme abbrechen und die Änderung prüfen.

Fingerabdruck des Schlüssels: `C30A 944C A20F 3B39 547E C0C3 DB7B 5C74 7941 B454`

Die frühere Paketquelle unter `danielknoop.github.io/ttyebus` ist abgelöst und bekommt keine neuen Pakete. Falls sie eingerichtet ist, zuerst entfernen. Installierte Pakete bleiben erhalten.

```sh
sudo rm /etc/apt/sources.list.d/ttyebus.sources /etc/apt/keyrings/ttyebus.gpg
```

```sh
(
  set -eu
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  cd "$tmp"
  base=https://danielknoop.github.io/apt
  curl -fsSL "$base/danielknoop.gpg" -o danielknoop.gpg
  curl -fsSL "$base/danielknoop.sources" -o danielknoop.sources
  sha256sum -c - <<'SUMS'
19a2c721522dfd4e841f5c62411c0b5df42459050d5487d06eb8cefb975bc9ea  danielknoop.gpg
eb16c2a034320bb639728b51e67f4762d82558c5107183514794e5800ddab27c  danielknoop.sources
SUMS
  sudo install -d -m 0755 /etc/apt/keyrings
  sudo install -m 0644 danielknoop.gpg /etc/apt/keyrings/danielknoop.gpg
  sudo install -m 0644 danielknoop.sources /etc/apt/sources.list.d/danielknoop.sources
)
```

### 2. Paket installieren und prüfen

Nach erfolgreicher Schlüsselprüfung und Einrichtung der Quelle ausführen.

```sh
sudo apt update && sudo apt install ttyebus
dkms status -m ttyebus
modinfo -n ttyebus
```

Für den laufenden Kernel sollte DKMS `installed` melden und der Modulpfad unter `updates/dkms/` liegen. Bei Kernelupdates baut DKMS das Modul für passende v6-Kernel mit installierten Headern neu. Vor dem Neustart den Status für den neuen Kernel prüfen.

**Die Installation aktiviert den Treiber nicht automatisch.** Das Paket legt das Overlay unter `/usr/share/ttyebus-dkms/ttyebus-zero-w.dtbo` ab. Bootkonfiguration, Overlay auf der Bootpartition und die Geräteauswahl von ebusd bleiben unverändert. Vor der Umstellung auf `/dev/ttyebus` die Abschnitte [Treiber](#treiber) und [Prüfgrenzen](#prüfgrenzen) beachten.

### 3. PL011 und ebusd einrichten

Nur für die erstmalige Umstellung. Bei einem bereits eingerichteten System die Einträge prüfen und nicht doppelt einfügen. Vor Änderungen die Bootpartition und die ebusd-Konfiguration sichern. Einen Zugang über WLAN oder die SD-Karte für den Rückweg bereithalten.

1. GPIO14 und GPIO15 müssen für den eBUS-Adapter frei sein. Die serielle Anmeldekonsole in `sudo raspi-config` abschalten und die UART-Hardware aktivieren. In `/boot/firmware/cmdline.txt` darf keine Konsole auf `serial0`, `ttyAMA0` oder `ttyS0` liegen. Die Datei bleibt einzeilig. Eine lokale Konsole wie `console=tty1` kann bleiben.
2. Falls der Bluetooth-Dienst `hciuart.service` vorhanden ist, mit `sudo systemctl disable --now hciuart.service` abschalten. Auf der getesteten Installation war er nicht vorhanden. Keine Kombination mit `miniuart-bt` verwenden. Siehe auch [Raspberry Pi UART-Konfiguration](https://www.raspberrypi.com/documentation/computers/configuration.html#configure-uarts).
3. Das Overlay auf die Bootpartition kopieren.

```sh
sudo install -m 0644 /usr/share/ttyebus-dkms/ttyebus-zero-w.dtbo /boot/firmware/overlays/ttyebus-zero-w.dtbo
```

In `/boot/firmware/config.txt` im für den Zero W gültigen Abschnitt diese Reihenfolge verwenden. Zuerst Bluetooth abschalten, danach den PL011 an ttyebus binden.

```ini
[all]
enable_uart=1
dtoverlay=disable-bt
dtoverlay=ttyebus-zero-w
```

In `/etc/default/ebusd` den bisherigen Geräteparameter in `EBUSD_OPTS` durch `--device=/dev/ttyebus` ersetzen. Die übrigen Optionen beibehalten. Der Dienst braucht Zugriff auf das Gerät (Modus 0600). Das Paket installiert keinen ebusd-Dienst. Erst nach erfolgreichem Modulbau und gesicherter Konfiguration mit `sudo reboot` neu starten.

### 4. Nach dem Neustart kontrollieren

```sh
dkms status -m ttyebus
modinfo -n ttyebus
ls -l /dev/ttyebus
readlink -f /sys/bus/platform/devices/20201000.serial/driver
systemctl is-active ebusd
ebusctl info
```

Der Treiberpfad muss auf `/sys/bus/platform/drivers/ttyebus` enden. Bei laufendem ebusd auf `signal: acquired` und die geladenen Geräte achten. Falls das Gerät fehlt, die Kernelmeldungen und die Overlays prüfen. Für die Rückkehr zur vorherigen Schnittstelle zuerst die gesicherten Boot- und Diensteinstellungen wiederherstellen und neu starten. Das Entfernen des Pakets allein setzt die Bootkonfiguration nicht zurück.

## Lokaler Build

Der Mac nutzt einen eigenen ARM64-Colima-Kontext. Für einen bereits eingerichteten Kontext genügen folgende Befehle im Checkout.

```sh
colima start --profile ttyebus-local --activate=false --mount "$(cd .. && pwd):w"
./build-local.sh
```

Bei der ersten Einrichtung nach dem Start stattdessen `./build-local.sh --prepare` verwenden. Die Vorbereitung lädt die in `packages.sha256` festgehaltenen Pakete aus dem Raspberry-Pi-Archiv sowie das Debian-Buildimage und die Compilerpakete. Der Cache liegt standardmäßig unter `../packages`. Der eigentliche Build läuft ohne Netzwerk und ohne Zugriff auf den Pi. Mit `colima stop --profile ttyebus-local` lässt sich die VM wieder stoppen.

Ziel ist ausschließlich `6.18.65+rpt-rpi-v6`. Der GCC-Crosscompiler erzeugt ARM32-Code. Die nativen ARM64-Werkzeuge werden für modpost durch den ARM32-Prüfer des Zielpakets unter qemu-arm ergänzt, weil die Größe der Device-ID-Einträge von der Zeigerbreite abhängt. Bei Kernelwechsel Header, Kbuild, Prüfwerte und Gerätebaum gemeinsam aktualisieren.

## Treiber

- Das Overlay ersetzt die kompatiblen Treiber am vorhandenen UART0-Knoten. Als Voraussetzung wurde im Modell zuerst `disable-bt` angewendet. GPIO14 und GPIO15 verwenden ALT0. Die Variante mit Bluetooth am Mini-UART ist ausgeschlossen.
- Der Plattformtreiber prüft Modell, UART0-Zuordnung, inaktiven UART1, fehlende aktive Kinder am PL011 und 48 MHz UART-Takt. Er nutzt die Ressourcen des Gerätebaums, exklusive Registerreservierung und einen dynamisch ermittelten IRQ. Die Bootkonfiguration und eventuelle weitere Pin-Nutzer müssen vor einem Einsatz separat geprüft werden.
- Einmaliges Öffnen von `/dev/ttyebus` (0600). 2400 Baud, 8N1, kein Hardware-FIFO. Empfang direkt im IRQ mit einem 512-Byte-Softwarepuffer. Je Schreibaufruf genau ein Byte für den direkten ebusd-Transport. Kein Enhanced-Adapter-Protokoll. Kein vollständiger Linux-TTY-Ersatz.
- Poll, nicht blockierendes und blockierendes Lesen sowie die von ebusd benötigten TCGETS, TCSETS, TCFLSH und FIONREAD sind implementiert. Unbekannte ioctls ergeben ENOTTY. Empfangsfehler setzen POLLERR und EIO bis zum Eingangsflush oder erneuten Öffnen. Bei Abbindung werden wartende Leser geweckt, bestehende Deskriptoren behalten eine Referenz ohne weiteren Hardwarezugriff.

## Prüfgrenzen

`make check` prüft das Modul mit Warnungen als Fehler, ELF-Klasse, vermagic, Alias und importierte Symbolversionen gegen Module.symvers. Die Gerätebaumtests verwenden den originalen Zero-W-Baum und zwei negative Bluetooth-Varianten. Das Registermodell testet Initialisierung, Baudteiler, FIFO, alle 256 Bytewerte, Empfangsfehler, Puffergrenzen und Abschalten. Der ARM32-Modustest bildet die Einstellungen aus SerialTransport von ebusd 26.1 nach.

Das Registermodell simuliert keine realen Interrupts oder elektrischen Signale. Die lokalen Tests laden kein Modul. Die separate Hardwareprüfung deckt weder alle Fehlerpfade noch Kernelupdates ab. Vor einem eigenen Versuch Bootpartition und Dienstkonfiguration sichern. Die vorhandene UART-Belegung, die serielle Konsole und weitere Pin-Nutzer prüfen. Insbesondere vor der Umstellung den ebusd-Autostart kontrollieren. Das Overlay verändert die Gerätezuordnung bereits beim Booten.

Ein automatisches Ausweichen auf einen anderen UART kann einen Treiberausfall verdecken. Den verwendeten Gerätepfad und die Treiberbindung beim Dienststart prüfen. Vor einem Kernelwechsel muss ein passendes Modul für die neue Kernelversion vorliegen.
