/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TTYEBUS_GPIO_TELEGRAMM_RX_H
#define TTYEBUS_GPIO_TELEGRAMM_RX_H
#include "empfang.h"

/* Unter dem Portlock. Nur zählen, keine Entscheidung hängt davon ab.
 * wartend: Auftrag noch vor dem eigenen Start, eigen: laufende Fahrt. */
static struct gpio_luecken {
	unsigned int zahl[GPIO_GRUENDE], wartend, eigen, grund;
	u64 zeit_us, spaet_us; /* letzte Lücke, Verspätung des Stopbit-Timers */
} luecken;

/* Vor der Verarbeitung fragen, danach kann der Auftrag beendet sein. */
enum gpio_lage { GPIO_FREMD, GPIO_WARTEND, GPIO_EIGEN };
static inline enum gpio_lage gpio_lage(const struct tg *t)
{
	if (!t->aktiv)
		return GPIO_FREMD;
	return t->phase == TG_WARTE_SYN || !t->ergebnis.tx_us ? GPIO_WARTEND : GPIO_EIGEN;
}

static inline void gpio_luecke(enum gpio_lage lage, enum gpio_grund grund,
			       u64 us, u64 spaet_us)
{
	luecken.zahl[grund]++;
	luecken.wartend += lage == GPIO_WARTEND;
	luecken.eigen += lage == GPIO_EIGEN;
	luecken.grund = grund;
	luecken.zeit_us = us;
	luecken.spaet_us = spaet_us;
}

/* Nur eine Leitung. Die Grenzen müssen am Aufbau bestimmt sein.
 * Null (Voreinstellung) erlaubt keine Sendung. Je 1 µs Reserve für
 * das Runden von Start-IRQ und letzter Prüfung auf ganze µs. */
static unsigned int irq_max_us, tx_max_us;
static u64 letzte_fallend;
module_param(irq_max_us, uint, 0400);
module_param(tx_max_us, uint, 0400);

static bool gpio_budget(void)
{
	return irq_max_us == 2 && tx_max_us == 55;
}

static u64 gpio_us(u64 ns)
{
	return div_u64(ns, NSEC_PER_USEC);
}

/* Die letzte fallende SYN-Flanke liegt sieben Bit nach dem Start.
 * Große Abweichungen sperren zusätzlich. Keine Korrektur des Zeitstempels
 * und kein Ersatz für die absolute Laufzeitgrenze aller IRQs. */
static void gpio_syn(struct labor *l, u64 start_ns)
{
	u64 start = gpio_us(start_ns);
	u64 sieben = 2916667, toleranz = LABOR_TV_MAX * 1000;

	takt_messen();
	if (!l->kern.aktiv || l->kern.phase != TG_WARTE_SYN || mess.gesperrt)
		return;
	if (takt.wild) {
		takt.aus++;
		return;
	}
	mess.suche = start + 44840 + takt_mehr(44840);
	if (!mess.zugeordnet || mess.zugeordnet != start)
		return;
	mess.zugeordnet = 0;
	if (!gpio_budget() || start <= irq_max_us ||
	    letzte_fallend < start_ns + sieben - toleranz ||
	    letzte_fallend > start_ns + sieben + toleranz)
		return;
	/* Letzte HIGH-Probe bis erste LOW-Probe höchstens 2 µs,
	 * dazu je eine µs für Abrundung beider Zeitmessungen. */
	mess.passend++;
	labor_syn_start(l, mess.high + takt_mehr(4303), irq_max_us + 1, tx_max_us + 1);
}

/* Unter dem Portlock. IRQ-Zeit ist keine physische SYN-Startreferenz.
 * Empfangszeit im Telegrammmodus bleibt die Entscheidung am Zeichenende. */
static inline bool gpio_tg_eingang(struct eb_port *p, struct gpio_rx *r,
				   u64 ns, bool flanke, int pegel)
{
	struct gpio_zeichen z;
	u64 us = div_u64(ns, NSEC_PER_USEC);
	u64 termin = r->termin_ns;
	unsigned int voll = p->stats.buffer_overflows;
	enum gpio_lage lage = gpio_lage(&p->labor.kern);
	int rc;

	if (!p->labor.modus || p->dead)
		return false;
	if (pegel < 0) {
		*r = (struct gpio_rx){0};
		gpio_luecke(lage, GPIO_PIN, us, 0);
		labor_rx(p, us, 0, false, true);
		return true;
	}
	if (flanke)
		direkt_marke(us, pegel);
	if (flanke && !pegel)
		letzte_fallend = ns;
	rc = flanke ? gpio_rx_flanke(r, ns, pegel, &z)
		    : gpio_rx_timer(r, ns, pegel, &z);
	if (!rc)
		return false;
	if (rc < 0)
		gpio_luecke(lage, r->grund, us, !flanke && ns > termin ?
			    div_u64(ns - termin, NSEC_PER_USEC) : 0);
	if (rc > 0) {
		if (z.byte == 0xaa && !r->termin_ns)
			gpio_syn(&p->labor, z.start_ns);
		/* Stopbit erst zu Ende laufen lassen. 10 Bit bei 2400 Baud. */
		labor_rx_ab(p, us, z.byte, true, false, gpio_us(z.start_ns + 4166667 + 999));
		if (p->stats.buffer_overflows != voll)
			gpio_luecke(lage, GPIO_RING, us, 0);
		return true;
	}
	/* Ein defektes Zeichen weckt sofort den Guard, blockiert aber
	 * nicht die nächsten Zeichen bis zur Abholung einer Lücke. */
	labor_rx(p, us, rc < 0 ? 0 : z.byte, true, rc < 0);
	if (p->stats.buffer_overflows != voll)
		gpio_luecke(lage, GPIO_RING, us, 0);
	return true;
}
#endif
