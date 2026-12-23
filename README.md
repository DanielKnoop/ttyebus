# ttyebus 2.0-dev für den Raspberry Pi Zero W

Entwicklungszweig von [eBUS/ttyebus 1.8](https://github.com/eBUS/ttyebus/tree/3212dcf9c1fe100fef90047e9e13aaecfddf64e2) für ebusd 26.1 im direkten seriellen Betrieb. Der ursprüngliche Quellstand von Galileo53 bleibt in Git erhalten. Lizenz GPL-3.0-or-later.

**Experimenteller Treiber für den Zero W, Stand 23.12.2026.** Auf einer einzelnen Anlage mit Raspberry Pi OS und Kernel 6.18.65+rpt-rpi-v6 getestet. Noch kein Nachweis für Dauerbetrieb, weitere Boards oder Kernel. Der Build ändert keine Bootdateien. Die alten Installationsziele sind entfernt.

## Hardwaretest

Mit deaktiviertem Bluetooth, PL011 und dem Overlay dieses Forks gelang ein kontrollierter Start. ebusd lud die drei Gerätekonfigurationen. Im sechsminütigen Messfenster waren alle 60 regulären Abfragen erfolgreich. Die verkürzte Gegenprobe mit demselben PL011 und dem Standardtreiber hatte 13 Timeouts bei 17 WTC-Abfragen. Nur die WTC-Konfiguration war in dieser Gegenprobe geladen. Die minimale Symbol-Latenz von ebusd betrug 4 ms mit ttyebus und 17 ms mit dem Standardtreiber.

Beim ersten separaten Empfangstest direkt nach dem Öffnen erschien einmal POLLERR. Nach erneutem Öffnen und Leeren des Eingangspuffers lief der Empfang. Die Ursache ist offen. Alle sechs getesteten Schreibvorgänge am Raumgerät und ihre Rückstellungen wurden quittiert und zurückgelesen. Ein Auftrag benötigte eine automatische Wiederholung. Keine allgemeine Aussage über die Fehlerfreiheit anderer Anlagen.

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
