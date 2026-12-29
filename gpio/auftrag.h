/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TELEGRAMMMODUS_AUFTRAG_H
#define TELEGRAMMMODUS_AUFTRAG_H

/* Nach paket.h und telegramm.h einbinden. Auftragsannahme unter dem Buslock.
 * Beide Endpunkte prüfen exakt dieselben unbenutzten Felder und Drahtgrenzen. */
static inline bool tg_paket_ok(const struct tg_paket *p)
{
    if (!p || p->version != TG_VERSION || !p->id ||
        p->ack_us || p->syn_us || p->fehler || p->abschluss ||
        p->n > TG_MAX_BEFEHL)
        return false;
    if (!tg_geschuetzt(p) && (p->zeit_us || p->antwort_us || p->ha_generation))
        return false;
    for (size_t i = p->n; i < sizeof p->daten; ++i)
        if (p->daten[i])
            return false;
    if (p->art == TG_STOPP)
        return !p->n && !p->frist_us && !p->flags;
    return p->art == TG_AUFTRAG && !(p->flags & 0xffff0000u) &&
           (p->flags & 255u) <= 25 && (p->flags >> 8) <= 25 &&
           p->frist_us <= 9223372036854775ULL; /* ktime_t in Nanosekunden */
}

static inline bool tg_auftrag(struct tg *t, const struct tg_paket *p, uint64_t jetzt)
{
    if (!tg_paket_ok(p))
        return false;
    if (p->art == TG_STOPP)
        return tg_abbruch(t, p->id, jetzt);

    unsigned fest = p->flags & 255u;
    unsigned mindestwert = fest < 3 ? 3 : fest;
    if (t->letzte_id) {
        /* Die Konfiguration ist verbindungsweit. Nur die Zahl erkannter
         * Master darf im Automatikmodus im laufenden Betrieb steigen. */
        if (t->automatisch != (fest == 0) || (fest && mindestwert != t->sperr_syn))
            return false;
        if (!tg_start(t, p->id, p->daten, p->n, jetzt, p->frist_us))
            return false;
    } else {
        /* Ein ungültiger erster Befehl darf keine Sperre verändern. */
        unsigned rest = t->rest_syn;
        unsigned vorher = t->sperr_syn;
        bool automatisch = t->automatisch;
        if (!tg_sperre(t, fest))
            return false;
        if (t->rest_syn < rest)
            t->rest_syn = rest;
        if (!tg_start(t, p->id, p->daten, p->n, jetzt, p->frist_us)) {
            t->rest_syn = rest;
            t->sperr_syn = vorher;
            t->automatisch = automatisch;
            return false;
        }
    }
    tg_masterzahl(t, p->flags >> 8);
    return true;
}
#endif
