# GPIO-Telegrammtreiber für den Raspberry Pi Zero W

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

## Stand

- Erprobt nur auf einem Raspberry Pi Zero W mit Kernel 6.18.65+rpt-rpi-v6,
  dort läuft seit dem 30.12.2026 der Stand 0.3. 0.4 behebt zusätzlich einen
  Kernelabsturz, wenn das Gerät ohne Sendefreigabe zum Lesen geöffnet wird.
  Diese Korrektur ist nur in einer VM geprüft.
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
