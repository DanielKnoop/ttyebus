/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "telegramm.h"

enum { ESC = 0xa9, SYN = 0xaa, ACK = 0, NAK = 0xff, BROADCAST = 0xfe };
enum { ECHO_US = 20000, EMPFANG_US = 70000 };

static uint8_t schritt(uint8_t crc, uint8_t byte)
{
    for (unsigned i = 0; i < 8; ++i)
        crc = (uint8_t)((crc << 1) ^ ((crc & 0x80) ? 0x9b : 0));
    return crc ^ byte;
}

uint8_t tg_crc(const uint8_t *daten, size_t n)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < n; ++i)
        crc = schritt(crc, daten[i]);
    return crc;
}

static bool master(uint8_t adresse)
{
    return ((1u << (adresse & 15)) & 0x808bu) &&
           ((1u << (adresse >> 4)) & 0x808bu);
}

bool tg_sperre(struct tg *t, unsigned masterzahl)
{
    if (t->letzte_id || masterzahl > 25)
        return false;
    t->automatisch = masterzahl == 0;
    t->sperr_syn = masterzahl < 3 ? 3 : masterzahl;
    t->rest_syn = t->automatisch ? 1 : 0;
    return true;
}

void tg_masterzahl(struct tg *t, unsigned anzahl)
{
    if (t->automatisch && anzahl <= 25 && anzahl > t->sperr_syn)
        t->sperr_syn = anzahl;
}

/* PlainDevice beginnt die Arbitrierung erst am SYN NACH Ablauf der
 * Sperre. Nie auf einem gepufferten SYN oder nach SYN / nur QQ / SYN.
 * Der Zähler gehört zum Bus und überlebt Auftragsende und ID-Wechsel. */
static bool syn_frei(struct tg *t, bool mehr)
{
    bool nur_qq = t->fremdzeichen == 1;
    t->syn_gesehen = true;
    t->fremdzeichen = 0;
    /* Auch ein sauber empfangenes gepuffertes SYN zählt eine laufende
     * Sperre herunter. Bei unklarer Arbitrierung zählt es nie. */
    if (nur_qq || (mehr && !t->rest_syn)) {
        if (!t->rest_syn)
            t->rest_syn = 1;
        return false;
    }
    if (t->rest_syn) {
        t->rest_syn--;
        return false;
    }
    return true;
}

static void verloren(struct tg *t, uint8_t fremd)
{
    t->rest_syn = master(fremd) ? 2 : 1;
    if ((fremd & 15) != (t->draht[0] & 15))
        t->rest_syn = t->sperr_syn ? t->sperr_syn : 3;
    t->syn_gesehen = true;
    t->fremdzeichen = 1;
}

static void kodieren(struct tg *t, uint8_t byte)
{
    if (byte == ESC || byte == SYN) {
        t->draht[t->laenge++] = ESC;
        byte -= ESC;
    }
    t->draht[t->laenge++] = byte;
}

bool tg_start(struct tg *t, uint64_t id, const uint8_t *b, size_t n,
              uint64_t jetzt, uint64_t frist)
{
    if (t->aktiv || !id || id <= t->letzte_id || jetzt < t->jetzt_us ||
        jetzt >= frist || !b || n < 5 || n > TG_MAX_BEFEHL ||
        !master(b[0]) || b[1] == SYN || b[1] == ESC || n != 5u + b[4])
        return false;

    t->laenge = 0;
    for (size_t i = 0; i < n; ++i)
        kodieren(t, b[i]);
    kodieren(t, tg_crc(t->draht, t->laenge));
    t->ergebnis = (struct tg_ergebnis){ .id = id, .start_us = jetzt };
    t->letzte_id = id;
    t->jetzt_us = jetzt;
    t->frist_us = t->limit_us = frist;
    t->phase = TG_WARTE_SYN;
    t->aktiv = true;
    return true;
}

static int ende(struct tg *t, enum tg_fehler grund)
{
    struct tg_ergebnis *e = &t->ergebnis;
    if (e->abschluss == TG_GESENDET && grund != TG_OK)
        e->abschluss = TG_FEHLT;
    if (e->fehler == TG_OK)
        e->fehler = grund;
    e->ende_us = t->jetzt_us;
    t->aktiv = false;
    t->phase = TG_RUHE;
    return -1;
}

static void frist(struct tg *t, unsigned dauer)
{
    t->limit_us = t->frist_us;
    if (dauer < t->frist_us - t->jetzt_us)
        t->limit_us = t->jetzt_us + dauer;
}

static int sende(struct tg *t, enum tg_phase phase, uint8_t byte)
{
    t->phase = phase;
    t->echo = byte;
    frist(t, ECHO_US);
    return byte;
}

static int abschluss(struct tg *t)
{
    /* OSI I/II §6.4. Nach Quittierung oder vollständigem Rundruf auch
     * bei verlorenem Schluss-Echo sperren. Erst fremde SYN zählen. */
    t->rest_syn = t->sperr_syn ? t->sperr_syn : 3;
    t->ergebnis.syn_us = t->jetzt_us;
    t->ergebnis.abschluss = TG_GESENDET;
    return sende(t, TG_SENDE_SYN, SYN);
}

void tg_qq_start(struct tg *t, uint64_t jetzt)
{
    t->jetzt_us = t->ergebnis.tx_us = jetzt;
    frist(t, ECHO_US);
}

static int befehl(struct tg *t)
{
    t->pos = 0;
    if (++t->ergebnis.befehle == 1)
        t->ergebnis.tx_us = t->jetzt_us;
    return sende(t, TG_BEFEHL, t->draht[0]);
}

static int antwort(struct tg *t)
{
    t->phase = TG_ANTWORT;
    t->escape = false;
    t->crc = 0;
    t->ergebnis.n = 0;
    t->ergebnis.antworten++;
    frist(t, EMPFANG_US);
    return -1;
}

static int daten(struct tg *t, uint8_t roh)
{
    struct tg_ergebnis *e = &t->ergebnis;
    uint8_t byte = roh;
    if (t->phase == TG_ANTWORT)
        t->crc = schritt(t->crc, roh);
    if (t->escape) {
        if (roh > 1)
            return ende(t, TG_FORMAT);
        byte += ESC;
        t->escape = false;
    } else if (roh == ESC) {
        t->escape = true;
        return -1;
    }

    if (t->phase == TG_ANTWORT_CRC) {
        if (byte == t->crc) {
            e->gueltig = true;
            e->antwort_us = t->jetzt_us;
            return sende(t, TG_SENDE_ACK, ACK);
        }
        /* eBUS §7.3–7.6: Auch der zweite Fehler bekommt ein NAK.
         * Der CRC-Fehler bleibt bei fehlendem NAK-Echo erhalten. */
        if (e->antworten == 2)
            e->fehler = TG_CRC;
        return sende(t, TG_SENDE_NAK, NAK);
    }

    if (e->n == 0 && byte > TG_MAX_DATEN)
        return ende(t, TG_FORMAT);
    e->antwort[e->n++] = byte;
    if (e->n == 1u + e->antwort[0])
        t->phase = TG_ANTWORT_CRC;
    return -1;
}

int tg_tick(struct tg *t, uint64_t jetzt)
{
    if (!t->aktiv)
        return -1;
    if (jetzt < t->jetzt_us)
        return ende(t, TG_FORMAT);
    t->jetzt_us = jetzt;
    if (jetzt >= t->frist_us)
        return ende(t, TG_FRIST);
    if (jetzt >= t->limit_us)
        return ende(t, TG_TIMEOUT);
    return -1;
}

static int eingang(struct tg *t, uint8_t byte)
{
    struct tg_ergebnis *e = &t->ergebnis;
    if (t->phase == TG_WARTE_SYN) {
        if (byte != SYN || t->jetzt_us <= e->start_us)
            return -1;
        t->syn_gesehen = false;
        return befehl(t);
    }
    if (byte == SYN) {
        /* Auch das eigene Abschluss-Echo oder ein unerwartetes SYN ist
         * die Grenze für ein unmittelbar folgendes einzelnes QQ. */
        t->syn_gesehen = true;
        t->fremdzeichen = 0;
        if (t->phase != TG_SENDE_SYN)
            return ende(t, TG_SYN);
    }

    frist(t, EMPFANG_US);
    switch (t->phase) {
    case TG_ANTWORT:
    case TG_ANTWORT_CRC:
        return daten(t, byte);
    case TG_QUITTUNG:
        if (byte == NAK)
            return e->befehle == 1 ? befehl(t) : ende(t, TG_NAK);
        if (byte != ACK)
            return ende(t, TG_ACK);
        if (!master(t->draht[1]))
            return antwort(t);
        e->bestaetigt = true;
        e->ack_us = t->jetzt_us;
        return abschluss(t);
    default:
        break;
    }

    if (byte != t->echo) {
        if (t->phase == TG_BEFEHL && t->pos == 0 && e->befehle == 1) {
            verloren(t, byte);
            return ende(t, TG_BUS);
        }
        return ende(t, TG_ECHO);
    }
    switch (t->phase) {
    case TG_BEFEHL:
        if (++t->pos < t->laenge)
            return sende(t, TG_BEFEHL, t->draht[t->pos]);
        if (t->draht[1] == BROADCAST)
            return abschluss(t);
        t->phase = TG_QUITTUNG;
        return -1;
    case TG_SENDE_NAK:
        return e->antworten == 1 ? antwort(t) : ende(t, TG_CRC);
    case TG_SENDE_ACK:
        e->bestaetigt = true;
        e->ack_us = t->jetzt_us;
        return abschluss(t);
    case TG_SENDE_SYN:
        e->abschluss = TG_BESTAETIGT;
        return ende(t, TG_OK);
    default:
        return ende(t, TG_FORMAT);
    }
}

static int empfang(struct tg *t, uint64_t jetzt, uint8_t byte, bool fehler, bool mehr)
{
    /* Beim Start rückständige UART-Ereignisse mit Originalzeit ausleiten.
     * Sie dürfen weder einen neuen Auftrag starten noch dessen Uhr verstellen. */
    if (mehr && t->phase == TG_WARTE_SYN && jetzt < t->ergebnis.start_us)
        return -1;
    tg_tick(t, jetzt);
    if (!t->aktiv || t->phase == TG_WARTE_SYN) {
        if (!fehler && byte == SYN) {
            if (!syn_frei(t, mehr))
                return -1;
        } else if (!fehler && t->syn_gesehen && t->fremdzeichen < 2) {
            ++t->fremdzeichen;
        }
        if (!t->aktiv)
            return -1;
    }
    struct tg_ergebnis *e = &t->ergebnis;
    if (t->phase != TG_WARTE_SYN) {
        if (e->rx_n >= sizeof e->rx)
            return ende(t, TG_VERLUST);
        e->rx[e->rx_n++] = byte;
    }
    if (fehler)
        return ende(t, TG_UART);
    int tx = eingang(t, byte);
    if (mehr && tx >= 0) {
        /* Folgezeichen kam vor der Sendung: kein verlässliches Echo möglich. */
        if (t->phase == TG_SENDE_SYN) {
            e->syn_us = 0;
            e->abschluss = TG_OFFEN;
        }
        return ende(t, TG_BUS);
    }
    return tx;
}

int tg_rx(struct tg *t, uint64_t jetzt, uint8_t byte, bool fehler)
{
    return empfang(t, jetzt, byte, fehler, false);
}

int tg_rx_puffer(struct tg *t, uint64_t jetzt, uint8_t byte, bool fehler)
{
    return empfang(t, jetzt, byte, fehler, true);
}

bool tg_abbruch(struct tg *t, uint64_t id, uint64_t jetzt)
{
    if (!t->aktiv || id != t->ergebnis.id)
        return false;
    tg_tick(t, jetzt);
    if (!t->aktiv)
        return false;
    ende(t, TG_ABBRUCH);
    return true;
}

/* Der Treiber hat das erste QQ wegen ungesicherten SYN-Alters
 * nicht ausgegeben. Auftrag, Sperrzähler und absolute Frist bleiben.
 * Ein fremdes Einzelzeichen nach diesem SYN weiter berücksichtigen. */
void tg_syn_auslassen(struct tg *t, uint64_t jetzt)
{
    t->ergebnis.tx_us = 0;
    t->ergebnis.befehle = 0;
    t->syn_gesehen = true;
    t->phase = TG_WARTE_SYN;
    t->limit_us = t->frist_us;
    tg_tick(t, jetzt);
}

void tg_bus_belegt(struct tg *t, uint64_t jetzt)
{
    if (!t->aktiv)
        return;
    if (t->phase == TG_BEFEHL && !t->pos && !t->ergebnis.tx_us) {
        t->syn_gesehen = true;
        t->fremdzeichen = 0;
        if (!t->rest_syn)
            t->rest_syn = 1;
    }
    t->jetzt_us = jetzt;
    ende(t, TG_BUS);
}

void tg_verlust(struct tg *t, uint64_t jetzt)
{
    tg_tick(t, jetzt);
    if (t->aktiv)
        ende(t, TG_VERLUST);
}

void tg_reset(struct tg *t)
{
    *t = (struct tg){
        .letzte_id = t->letzte_id, .automatisch = t->automatisch,
        .sperr_syn = t->sperr_syn, .rest_syn = t->rest_syn,
    };
    if (t->automatisch && !t->rest_syn)
        t->rest_syn = 1;
}
