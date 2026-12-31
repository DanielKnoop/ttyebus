# GPIO-Telegrammtreiber für den Raspberry Pi Zero W und Zero 2 W

Entwicklungsstand. Statt einzelner Bytes nimmt der Treiber ganze eBUS-Aufträge
an und führt Arbitrierung, Echoprüfung, Quittung und Abschluss-SYN im Kernel
aus. GPIO15 empfängt über Flanken-Interrupts, der PL011 sendet auf GPIO14.

Der Treiber nimmt ausschließlich die Lese- und Scanbefehle aus der Liste in
`paket.h` an und dazu die Einstellungen am Raumgerät aus `tg_schreiben`. Alles
andere lehnt er mit `EACCES` ab. Beides passt zu einer bestimmten
Weishaupt-Anlage (WTC SW0306, WCM-FB SW9634, WRSol SW2422) mit
ebusd-Adresse 31. Für andere Anlagen ist es anzupassen, in derselben Fassung
auch in ebusd.

Schreiben geht nur an Adresse 35 mit Dienst 5023, richtigem Prüfbyte und
zulässigem Wert: Einstellungen und Uhr mit Absender `ff`, Zeitprogramme mit
`31`. Am Gerät bestätigt ist mit diesem Treiber bisher nur die
Normaltemperatur (Register 0500). Die übrigen Register stammen aus den
geladenen ebusd-Definitionen. An die WTC schreibt der Treiber nie.

## Adapter und Enhanced-Modus

Wie `ttyebus` ist der Treiber für [Adapter ohne Mikrocontroller](../README.md#passender-ebus-adapter)
gedacht und an einem v2.x erprobt. Für einen v3.x im Enhanced-Modus ist er nicht geeignet.

Das [Enhanced-Protokoll](https://github.com/john30/ebusd/blob/master/docs/enhanced_proto.md)
und dieser Treiber lösen ähnliche Aufgaben, aber in unterschiedlichem Umfang:

| Aufgabe | `ttyebus` | Enhanced-Modus | GPIO-Telegrammtreiber |
|---|---|---|---|
| Sendestart (Arbitrierung) | ebusd | Adapter | Treiber |
| Weitere Bytes senden | ebusd | ebusd, einzeln | Treiber |
| Quittung und Abschluss-SYN | ebusd | ebusd | Treiber |
| Normales ebusd | ja | ja | nein |

Weil der Auftrag vollständig vorliegt, prüft der Treiber ihn gegen die erlaubten
Befehle, bevor das erste Byte auf den Bus geht.

## Stand

- **Zero 2 W:** 0.5 läuft seit dem 30.12.2026 an einer Anlage mit dem
  32-Bit-Kernel 6.18.65+rpt-rpi-v7. Lesen und Schreiben der Normaltemperatur
  sind bestätigt. In der ersten Nacht (rund 9,5 Stunden) gab es 2149
  Sendestarts, keinen davon verspätet. Ein Langzeitnachweis fehlt.
- **Zero W:** Mit Kernel 6.18.65+rpt-rpi-v6 lief der Stand 0.3 knapp 13 Stunden.
  0.4 (Kernelabsturz beim lesenden Öffnen ohne Sendefreigabe) und 0.5 sind
  dort nur gebaut und nicht am Gerät erprobt.
- Der Treiber gleicht bei jedem SYN die normale Uhr mit
  `CLOCK_MONOTONIC_RAW` ab. Ohne das fand er nach einem Neustart 29 Sekunden
  lang keinen Sendezeitpunkt, weil der Zeitdienst die Uhr schnell nachzog.
  Geprüft bis 4000 ppm Abweichung, bei 5000 ppm brachen Aufträge ab.
- `irq_max_us=2 tx_max_us=55` gelten für diesen Aufbau und Kernel. Andere
  Werte lehnt das Modul zum Senden ab.
- Benötigt den ebusd-Zweig
  [dev/ttyebus-gpio-telegramm](https://github.com/DanielKnoop/ebusd/tree/dev/ttyebus-gpio-telegramm).
  Ein normales ebusd kann das Gerät nicht verwenden.

## Zero 2 W

Raspberry Pi OS Lite mit 32 Bit. In `/boot/firmware/config.txt`:

```ini
arm_64bit=0
enable_uart=1
core_freq=250
dtoverlay=disable-bt
dtoverlay=ttyebus-gpio-tx
gpio=14=ip,pu
```

Das Overlay muss dort beim Start geladen werden, `dtoverlay` im laufenden
Betrieb reicht nicht. Bis zum Laden des Moduls bleibt GPIO14 ein Eingang. Zum
Laden genügt dann `insmod` beziehungsweise `modprobe` mit denselben Parametern.

## Bauen und laden

```sh
make KDIR=/pfad/zu/den/kernel-headern
```

Bluetooth muss wie beim normalen Treiber abgeschaltet sein. ebusd stoppen,
dann am Zero W statt `ttyebus` laden:

```sh
rmmod ttyebus
dtoverlay -d . ttyebus-gpio-tx
insmod ttyebus_gpio_direkt.ko irq_max_us=2 tx_max_us=55
```

Das Gerät heißt `/dev/ttyebus_gpio`. Zurück geht es in umgekehrter
Reihenfolge mit `rmmod ttyebus_gpio_direkt`, `dtoverlay -r ttyebus-gpio-tx`
und `modprobe ttyebus`.

Zähler stehen unter `/sys/module/ttyebus_gpio_direkt/parameters/` in `timing`
und `gaps`, die Abweichung der Uhr als `clock_ppm`. Bei drei Echos in Folge außerhalb des Zeitfensters sendet der
Treiber bis zum Neuladen nicht mehr (`blocked=1`).
