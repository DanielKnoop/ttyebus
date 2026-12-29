// SPDX-License-Identifier: GPL-3.0-or-later
/* Uhr in ganzen µs, gemeinsamer Portlock.
 * Eine Vorhersage darf nur die Beobachtung starten, niemals den TX.
 * 55 µs bis zum Echo sind der am Pi beobachtete Höchstwert, keine
 * Hardwaregarantie. Erstes Echo daher auch direkt am Pin nachmessen. */
struct direkt {
	u64 suche, high, low, zugeordnet, echo_von, echo_bis;
	unsigned int fenster, kanten, breit, passend, spaet, starts, gesperrt;
	unsigned int verletzt, folge; /* Echo außerhalb, gesamt und in Folge */
};
#define DIREKT_FOLGE 3
static struct direkt mess;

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

	mess.suche = 0;
	mess.starts++;
	mess.echo_von = mess.echo_bis = 0;
	while (vor < tx + 65) {
		int pin = tx_pegel();

		if (!pin) {
			u64 low = eb_mono_us();

			if (high) {
				mess.echo_von = high - mess.high - 3;
				mess.echo_bis = low + 1 - mess.high;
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

	spin_lock_irqsave(&port.lock, flags);
	s = mess;
	e = port.labor.kern.ergebnis;
	spin_unlock_irqrestore(&port.lock, flags);
	return sysfs_emit(buf, "id=%llu windows=%u edges=%u wide=%u matched=%u late=%u starts=%u blocked=%u echo_out=%u echo_min=%llu echo_max=%llu tx_us=%llu error=%u end=%u ack_us=%llu syn_us=%llu\n",
		e.id, s.fenster, s.kanten, s.breit, s.passend, s.spaet, s.starts,
		s.gesperrt, s.verletzt, s.echo_von, s.echo_bis, e.tx_us, e.fehler, e.abschluss,
		e.ack_us, e.syn_us);
}
static const struct kernel_param_ops direkt_ops = { .get = direkt_status };
module_param_cb(timing, &direkt_ops, NULL, 0400);
