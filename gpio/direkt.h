// SPDX-License-Identifier: GPL-3.0-or-later
/* Uhr in ganzen µs, gemeinsamer Portlock.
 * Eine Vorhersage darf nur die Beobachtung starten, niemals den TX.
 * 55 µs bis zum Echo sind der am Pi beobachtete Höchstwert, keine
 * Hardwaregarantie. Erstes Echo daher auch direkt am Pin nachmessen. */
#include <linux/math64.h>
#include <linux/timekeeping.h>

struct direkt {
	u64 suche, high, low, zugeordnet, echo_von, echo_bis;
	unsigned int fenster, kanten, breit, passend, spaet, starts, gesperrt;
	unsigned int verletzt, folge; /* Echo außerhalb, gesamt und in Folge */
};
#define DIREKT_FOLGE 3
static struct direkt mess;

/* Die normale Uhr folgt dem Zeitserver und läuft dabei kurz schneller oder
 * langsamer. Bis zur Suche sind es 44,8 ms, 2000 ppm schieben die Flanke
 * schon aus dem Fenster und den Sendestart um 9 µs. Bei jedem SYN daher mit
 * der unbeeinflussten Uhr vergleichen und genau diese Abstände umrechnen.
 * Zeitstempel, Timer und Fristen bleiben auf CLOCK_MONOTONIC. */
#define TAKT_GRENZE 10000000 /* ppb, darüber nicht senden */
static struct takt {
	u64 mono_ns, raw_ns;
	s64 ppb;
	unsigned int ppm_max, aus;
	bool wild;
} takt;

/* Beide Zeiten aus demselben Zählerstand. boot läuft wie monotonic. */
static void takt_uhren(u64 *mono, u64 *raw)
{
	struct system_time_snapshot s;

	ktime_get_snapshot(&s);
	*mono = ktime_to_ns(s.boot);
	*raw = ktime_to_ns(s.raw);
}

static void takt_messen(void)
{
	u64 mono, raw, dm, dr;
	s64 ppb;
	unsigned int ppm;

	takt_uhren(&mono, &raw);
	dm = mono - takt.mono_ns;
	dr = raw - takt.raw_ns;
	if (!takt.raw_ns || dr > 200000000) {
		/* Kein frischer Vergleich, den letzten Wert behalten. */
		takt.mono_ns = mono;
		takt.raw_ns = raw;
		return;
	}
	if (dr < 20000000)
		return; /* zu kurz für ein genaues Verhältnis */
	takt.mono_ns = mono;
	takt.raw_ns = raw;
	ppb = div64_s64((s64)(dm - dr) * 1000000000, (s64)dr);
	takt.wild = ppb > TAKT_GRENZE || ppb < -TAKT_GRENZE;
	takt.ppb = takt.wild ? 0 : ppb;
	ppm = (unsigned int)div64_s64(ppb < 0 ? -ppb : ppb, 1000);
	if (ppm > takt.ppm_max)
		takt.ppm_max = ppm;
}

/* Um so viel ist ein Abstand auf der normalen Uhr länger, gerundet. */
static int takt_mehr(unsigned int us)
{
	s64 x = takt.ppb * us;

	return (int)div64_s64(x + (x < 0 ? -500000000 : 500000000), 1000000000);
}

static bool direkt_lesen(const struct tg_paket *q)
{
	return q->art == TG_STOPP ||
		(q->art == TG_AUFTRAG && !tg_geschuetzt(q));
}

/* Erst nach sauberem SYN mit wartender Lesung, maximal 95 µs.
 * Älteste mögliche HIGH-Zeit vor der Ablesung, LOW danach. */
static void direkt_suche(struct labor *l, u64 jetzt)
{
	u64 bis = mess.suche + 95, vor = jetzt, high = 0;

	mess.suche = mess.low = mess.zugeordnet = 0;
	if (!l->kern.aktiv || l->kern.phase != TG_WARTE_SYN ||
	    l->kern.rest_syn || rx.termin_ns || !tx_aktiv || mess.gesperrt)
		return;
	mess.fenster++;
	while (vor < bis) {
		int pin = tx_pegel();

		if (!pin) {
			u64 low = eb_mono_us();

			if (!high || low > bis)
				return;
			mess.kanten++;
			if (low - high > 2) {
				mess.breit++;
				return;
			}
			mess.high = high;
			mess.low = low;
			return;
		}
		if (pin != 1)
			return;
		high = vor;
		vor = eb_mono_us();
	}
}

/* Die Marke gilt nur für die unmittelbar folgende Startflanke.
 * Der Decoder verwendet weiter seinen IRQ. Eine überalterte, fremde
 * oder gestörte Folge bekommt keine Freigabe. */
static void direkt_marke(u64 us, int pin)
{
	if (!rx.termin_ns && pin == 0)
		mess.zugeordnet = mess.low && us >= mess.low && us - mess.low <= 100 ? us : 0;
	mess.low = 0;
}

static void direkt_echo(u64 tx)
{
	u64 vor = eb_mono_us(), high = 0;
	/* Echoabstand in unverstellter Zeit angeben und prüfen. */
	u64 bezug = mess.high + takt_mehr(4303);

	mess.suche = 0;
	mess.starts++;
	mess.echo_von = mess.echo_bis = 0;
	while (vor < tx + 65) {
		int pin = tx_pegel();

		if (!pin) {
			u64 low = eb_mono_us();

			if (high) {
				mess.echo_von = high - bezug - 3;
				mess.echo_bis = low + 1 - bezug;
				if (mess.echo_von >= 4300 && mess.echo_bis <= 4359) {
					mess.folge = 0;
					return;
				}
			}
			break;
		}
		if (pin != 1)
			break;
		high = vor;
		vor = eb_mono_us();
	}
	/* Begonnene Fahrt geordnet beenden. Der Telegrammkern prüft jedes
	 * Echozeichen selbst. Einzelne Ausreißer nur zählen, nach drei in
	 * Folge keine weitere Arbitrierung bis zum Modulwechsel. */
	mess.verletzt++;
	if (++mess.folge >= DIREKT_FOLGE)
		mess.gesperrt = 1;
}

static int direkt_status(char *buf, const struct kernel_param *kp)
{
	unsigned long flags;
	struct direkt s;
	struct tg_ergebnis e;
	struct takt k;

	spin_lock_irqsave(&port.lock, flags);
	s = mess;
	k = takt;
	e = port.labor.kern.ergebnis;
	spin_unlock_irqrestore(&port.lock, flags);
	return sysfs_emit(buf, "id=%llu windows=%u edges=%u wide=%u matched=%u late=%u starts=%u blocked=%u echo_out=%u echo_min=%llu echo_max=%llu tx_us=%llu error=%u end=%u ack_us=%llu syn_us=%llu clock_ppm=%d clock_max=%u clock_off=%u\n",
		e.id, s.fenster, s.kanten, s.breit, s.passend, s.spaet, s.starts,
		s.gesperrt, s.verletzt, s.echo_von, s.echo_bis, e.tx_us, e.fehler, e.abschluss,
		e.ack_us, e.syn_us, (int)div64_s64(k.ppb, 1000), k.ppm_max, k.aus);
}
static const struct kernel_param_ops direkt_ops = { .get = direkt_status };
module_param_cb(timing, &direkt_ops, NULL, 0400);
