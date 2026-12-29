# GPIO-Telegrammtreiber für den Raspberry Pi Zero W

Entwicklungsstand. Statt einzelner Bytes nimmt der Treiber ganze eBUS-Aufträge
an und führt Arbitrierung, Echoprüfung, Quittung und Abschluss-SYN im Kernel
aus. GPIO15 empfängt über Flanken-Interrupts, der PL011 sendet auf GPIO14.

**Nur Lesen.** Der Treiber nimmt ausschließlich die Lese- und Scanbefehle aus
der Liste in `paket.h` an, alles andere lehnt er mit `EACCES` ab. Die Liste
passt zu einer bestimmten Weishaupt-Anlage (WTC SW0306, WCM-FB SW9634, WRSol
SW2422) mit ebusd-Adresse 31. Für andere Anlagen ist sie anzupassen, in
derselben Fassung auch in ebusd.

## Stand

- Erprobt nur auf einem Raspberry Pi Zero W mit Kernel 6.18.65+rpt-rpi-v6,
  dieser Stand
  läuft dort seit dem 29.12.2026. Der Maschinencode dieses Zweigs ist
  mit dem dort laufenden Modul identisch.
- `irq_max_us=2 tx_max_us=55` gelten für diesen Aufbau und Kernel. Andere
  Werte lehnt das Modul zum Senden ab.
- Benötigt den ebusd-Zweig
  [dev/ttyebus-gpio-telegramm](https://github.com/DanielKnoop/ebusd/tree/dev/ttyebus-gpio-telegramm).
  Ein normales ebusd kann das Gerät nicht verwenden.

## Bauen und laden

```sh
make KDIR=/pfad/zu/den/kernel-headern
```

Bluetooth muss wie beim normalen Treiber abgeschaltet sein. ebusd stoppen,
dann statt `ttyebus` laden:

```sh
rmmod ttyebus
dtoverlay -d . ttyebus-gpio-tx
insmod ttyebus_gpio_direkt.ko irq_max_us=2 tx_max_us=55
```

Das Gerät heißt `/dev/ttyebus_gpio`. Zurück geht es in umgekehrter
Reihenfolge mit `rmmod ttyebus_gpio_direkt`, `dtoverlay -r ttyebus-gpio-tx`
und `modprobe ttyebus`.

Zähler stehen unter `/sys/module/ttyebus_gpio_direkt/parameters/` in `timing`
und `gaps`. Bei drei Echos in Folge außerhalb des Zeitfensters sendet der
Treiber bis zum Neuladen nicht mehr (`blocked=1`).
