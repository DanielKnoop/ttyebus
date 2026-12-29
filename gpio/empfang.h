/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GPIO-Empfang, 2400 Baud, 8N1. Initialzustand {0}.
 * Flanken und Timer serialisiert in monotonen ns aufrufen.
 * Nach jedem Aufruf gilt termin_ns (0 = kein Timer).
 * Ergebnis: 1 gültiges Zeichen, 0 offen/idle, -1 Empfangsfehler. */
#ifndef EBUS_GPIO_EMPFANG_H
#define EBUS_GPIO_EMPFANG_H

struct gpio_zeichen {
	unsigned long long start_ns;
	unsigned char byte;
};

struct gpio_rx {
	unsigned long long start_ns, termin_ns;
	unsigned char pegel, bit, byte;
	unsigned char grund; /* nur nach Ergebnis -1 gültig */
};

/* Woran ein Zeichen gescheitert ist. PIN und RING meldet der Port. */
enum gpio_grund {
	GPIO_FLANKE,	/* Flanke im Prüfbereich des Stopbits */
	GPIO_DOPPELT,	/* gleicher Pegel zweimal, Flanke verpasst */
	GPIO_KURZ,	/* Startbit zu kurz */
	GPIO_TIMER,	/* Pegel am Timer passt nicht zur letzten Flanke */
	GPIO_LOW,	/* Stopbit fehlt */
	GPIO_PIN,	/* Pegel nicht lesbar */
	GPIO_RING,	/* Puffer voll, ebusd holt nicht ab */
	GPIO_GRUENDE
};

static inline int gpio_rx_fehler(struct gpio_rx *r, enum gpio_grund grund)
{
	r->termin_ns = 0;
	r->grund = grund;
	return -1;
}

/* Halbes Bit = 625000/3 ns. Immer vom Start aus runden. */
static inline unsigned int gpio_rx_mitte(unsigned int bit)
{
	return ((2 * bit + 1) * 625000U + 1) / 3;
}

/* Nominales Stopbitfenster (9 + 6/16 bis 9 + 9/16 Bit, eBUS OSI I/II §6.3).
 * Bei 00 früh prüfen, damit der Timer noch vor dem Folge-SYN liest.
 * Sonst bis zum Fensterende warten, besonders bei überlagerten SYN. */
#define GPIO_RX_STOP_VON_NS 3906250U
#define GPIO_RX_STOP_NS 3984375U

/* Bis zur Flanke galt der alte Pegel. Start- und acht Datenbitmitten. */
static inline int gpio_rx_bis(struct gpio_rx *r, unsigned long long ns,
			      struct gpio_zeichen *z)
{
	while (r->bit < 9 && ns >= r->start_ns + gpio_rx_mitte(r->bit)) {
		if (r->bit && r->pegel)
			r->byte |= 1U << (r->bit - 1);
		++r->bit;
	}
	if (ns < r->termin_ns)
		return 0;
	r->termin_ns = 0;
	if (!r->pegel)
		return gpio_rx_fehler(r, GPIO_LOW);
	z->start_ns = r->start_ns;
	z->byte = r->byte;
	return 1;
}

static inline int gpio_rx_flanke(struct gpio_rx *r, unsigned long long ns,
				 int pegel, struct gpio_zeichen *z)
{
	int rc = 0;

	if (r->termin_ns) {
		/* HIGH muss vor der Stopbitmitte erreicht sein. LOW im
		 * Prüfbereich ist weiterhin ein Fehler und kein neuer Start. */
		if (ns >= r->start_ns + (pegel ? gpio_rx_mitte(9) : GPIO_RX_STOP_VON_NS)
		    && ns < r->termin_ns) {
			r->pegel = pegel;
			return gpio_rx_fehler(r, GPIO_FLANKE);
		}
		/* Doppelter Pegel: Flanke fehlt. Zu kurzer Start: Störung. */
		if (pegel == r->pegel || ns < r->start_ns + gpio_rx_mitte(0)) {
			rc = gpio_rx_fehler(r, pegel == r->pegel ? GPIO_DOPPELT : GPIO_KURZ);
		} else {
			/* Erste steigende Flanke erst nach allen Datenbitmitten:
			 * eindeutiges 00. Auch hier muss der Timer HIGH sehen. */
			if (pegel && !r->bit && ns > r->start_ns + gpio_rx_mitte(8)
			    && ns < r->start_ns + GPIO_RX_STOP_VON_NS)
				r->termin_ns = r->start_ns + GPIO_RX_STOP_VON_NS;
			rc = gpio_rx_bis(r, ns, z);
		}
	}
	/* Ein verspäteter Timer darf die nächste Startflanke nicht kosten. */
	if (!r->termin_ns && pegel == 0) {
		r->start_ns = ns;
		r->termin_ns = ns + GPIO_RX_STOP_NS;
		r->bit = 0;
		r->byte = 0;
	}
	r->pegel = pegel;
	return rc;
}

static inline int gpio_rx_timer(struct gpio_rx *r, unsigned long long ns,
				int pegel, struct gpio_zeichen *z)
{
	if (!r->termin_ns || ns < r->termin_ns)
		return 0;
	if (pegel != r->pegel)
		return gpio_rx_fehler(r, GPIO_TIMER);
	return gpio_rx_bis(r, ns, z);
}

#endif
