/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TELEGRAMM_H
#define TELEGRAMM_H

#include <linux/types.h>

/* Nur Offline-Modell. Zeit monoton in µs. Pro Bus genau eine Instanz,
 * mit {0} initialisieren. Der Aufrufer serialisiert alle Ereignisse.
 * RX vor Start und nach Ende weiterhin dem unabhängigen Beobachter geben. */
enum tg_fehler {
    TG_OK, TG_SYN, TG_TIMEOUT, TG_ECHO, TG_BUS, TG_CRC, TG_NAK,
    TG_ACK, TG_UART, TG_ABBRUCH, TG_FRIST, TG_FORMAT, TG_VERLUST
};
enum tg_abschluss { TG_OFFEN, TG_GESENDET, TG_BESTAETIGT, TG_FEHLT };
enum tg_phase {
    TG_RUHE, TG_WARTE_SYN, TG_BEFEHL, TG_QUITTUNG, TG_ANTWORT,
    TG_ANTWORT_CRC, TG_SENDE_NAK, TG_SENDE_ACK, TG_SENDE_SYN
};

#define TG_MAX_DATEN 32
#define TG_MAX_BEFEHL (5 + TG_MAX_DATEN)
#define TG_MAX_DRAHT (2 * (TG_MAX_BEFEHL + 1))
/* Zwei Befehle mit ACK, zwei Antworten mit ACK, Abschluss-SYN.
 * Beliebig viele Zeichen vor der Arbitrierung gehören zum passiven Strom. */
#define TG_MAX_RX (2 * (TG_MAX_DRAHT + 1 + 2 * (TG_MAX_DATEN + 2) + 1) + 1)

struct tg_ergebnis {
    uint64_t id, start_us, tx_us, antwort_us, ack_us, syn_us, ende_us;
    enum tg_fehler fehler;
    enum tg_abschluss abschluss;
    bool gueltig, bestaetigt;
    uint8_t antwort[TG_MAX_DATEN + 1];  /* NN + dekodierte Daten */
    size_t n;                            /* nur bei gueltig auswerten */
    uint8_t rx[TG_MAX_RX];               /* ab QQ-Echo, inkl. Fehlerbyte */
    size_t rx_n;
    unsigned befehle, antworten;
};

struct tg {
    struct tg_ergebnis ergebnis;
    uint64_t letzte_id, jetzt_us, frist_us, limit_us;
    enum tg_phase phase;
    bool aktiv, escape;
    uint8_t draht[TG_MAX_DRAHT], echo, crc;
    size_t laenge, pos;
    unsigned sperr_syn, rest_syn;
    bool automatisch, syn_gesehen;
    unsigned fremdzeichen; /* 0, nur QQ oder mindestens zwei */
};

/* Anschluss am laufenden Bus (§6.4), kein Hochfahren des Netzes
 * (§6.4.1.1.1). Vor dem ersten Auftrag 1..25 wie --numbermasters
 * (mindestens drei Sperr-SYN nach Erfolg), 0 für automatische Erhöhung
 * und ein zusätzliches Beobachtungs-SYN beim Öffnen.
 * Ohne Konfiguration wie explizit 3. Im Automatikmodus meldet der externe
 * Busbeobachter die Zahl der bekannten Master einschließlich eigenem. */
bool tg_sperre(struct tg *t, unsigned masterzahl);
void tg_masterzahl(struct tg *t, unsigned anzahl);

/* Vollständiger dekodierter Befehl QQ ZZ PB SB NN Daten, ohne CRC.
 * IDs > 0 und streng steigend, Frist absolut und exklusiv. Genau ein
 * Ergebnisplatz, vor dem nächsten erfolgreichen Start auslesen.
 * Erst ein späteres, freies SYN löst die Arbitrierung aus. */
bool tg_start(struct tg *t, uint64_t id, const uint8_t *befehl, size_t n,
              uint64_t jetzt, uint64_t frist);

/* -1 heißt nichts senden, 0..255 genau dieses Byte sofort ausgeben.
 * RX bei schon gepufferten Folgebytes einzeln übergeben, dabei kein
 * Senden zulassen (tg_rx_puffer). Dasselbe gilt für den gesamten vor
 * Auftragsannahme gestauten RX-Bestand einschließlich letztem Byte.
 * Zum Zählen der Sperr-SYN auch ohne Auftrag jedes RX einmal liefern.
 * Frist spätestens bei limit_us bedienen. Vor Reset alte Timer abmelden
 * und RX-Reste ausschließlich an den passiven Beobachter leiten. */
int tg_rx(struct tg *t, uint64_t jetzt, uint8_t byte, bool fehler);
int tg_rx_puffer(struct tg *t, uint64_t jetzt, uint8_t byte, bool fehler);
int tg_tick(struct tg *t, uint64_t jetzt);
bool tg_abbruch(struct tg *t, uint64_t id, uint64_t jetzt);
void tg_syn_auslassen(struct tg *t, uint64_t jetzt);
/* Erst die tatsächliche QQ-Ausgabe setzt die Echo-Frist. */
void tg_qq_start(struct tg *t, uint64_t jetzt);
void tg_bus_belegt(struct tg *t, uint64_t jetzt);
void tg_verlust(struct tg *t, uint64_t jetzt);
/* Verbindungswechsel verwirft den Ergebnisplatz, behält die ID-Schranke. */
void tg_reset(struct tg *t);
uint8_t tg_crc(const uint8_t *daten, size_t n);

#endif
