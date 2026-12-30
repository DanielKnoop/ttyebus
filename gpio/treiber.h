/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Erster Teil vor eb_port. Implementierung nach den PL011-Zugriffen. */
#ifndef LABOR_FUNKTIONEN
#include <linux/eventfd.h>
#include "auftrag.h"
#define LABOR_RING 128
struct labor {
	struct tg kern;
	struct hrtimer timer;
	struct mutex lesen;
	struct eventfd_ctx *alarm;
	struct tg_paket ring[LABOR_RING];
	unsigned int kopf, anzahl;
	/* Ein unverbrauchtes SYN und die davon unabhängige Freigabefrist
	 * des angenommenen Auftrags. Null bedeutet jeweils keine. */
	u64 basis_us, frei_bis_us;
	/* Zeitfenster für genau das nächste RX-Zeichen, anschließend ggf.
	 * ein einziger Timertermin für das erste QQ. Null ohne Referenz. */
	u64 syn_ab, syn_bis, qq_us, qq_bis;
	/* Nur bei frühem RX im Stopbit. Erst danach weiter senden. */
	u64 folge_us;
	/* Nur zum Warten auf das erste QQ. Null deaktiviert den Laborversuch. */
	u64 leer_us, voll_us, probe_us;
	u64 anker_us;
	unsigned int fenster_us, vorlauf_us;
	bool anker_syn, geteilt;
	unsigned int syn_max_us, intervall_us;
	/* Die optionale HA-Bindung und ihre höchste Generation gehören dem
	 * Port. Ein Dateiwechsel beendet die Freigabe, nicht die Bindung. */
	u64 ha_generation, ha_ab_us, ha_bis_us;
	u64 auftrag_generation;
	bool gesperrt, ha_gebunden;
	bool modus, schliesst, stau, ergebnis, alarm_offen;
};

struct eb_port;
static inline int labor_vor_dr(struct eb_port *p);
static void labor_rx(struct eb_port *p, u64 jetzt, u8 byte, bool da, bool fehler);
#else
static_assert(sizeof(struct tg_paket) == TG_PAKET_SIZE);
static_assert(TG_MAX_DATEN + 1 <= sizeof_field(struct tg_paket, daten));
static_assert(TG_MAX_BEFEHL <= sizeof_field(struct tg_paket, daten));

/* IRQ, Timer und Prozesskontext unter demselben Portlock. Nie dort
 * hrtimer_cancel, Userspace-Kopien oder blockierende Aufrufe ausführen. */
static void labor_leeren(struct labor *l)
{
	/* Die Sperre gehört dem Port. IDs und Abschluss gehören zur alten Datei. */
	unsigned int rest = l->kern.rest_syn;

	/* SYN / einzelnes QQ / SYN bleibt auch über Close gesperrt.
	 * Keine alte SYN-Basis oder unvollständige Fahrt übernehmen. */
	if ((l->kern.syn_gesehen && l->kern.fremdzeichen == 1) ||
	    (l->kern.phase == TG_BEFEHL && !l->kern.pos)) {
		if (rest < 2)
			rest = 2;
	}
	l->kern = (struct tg){ .rest_syn = rest };
	l->kopf = l->anzahl = 0;
	l->syn_ab = l->syn_bis = l->qq_us = l->qq_bis = l->folge_us = 0;
	l->leer_us = l->voll_us = l->probe_us = 0;
	l->anker_us = l->vorlauf_us = 0;
	l->basis_us = l->frei_bis_us = 0;
	l->ha_ab_us = l->ha_bis_us = 0;
	l->auftrag_generation = 0;
	l->gesperrt = false;
	l->ergebnis = l->stau = l->alarm_offen = false;
}

/* Zusätzliche Weckleitung ohne Nutzdaten. Der geordnete Ring behält
 * die Lückenmarke. Den eventfd ausschließlich außerhalb des Locks holen
 * und freigeben. Solange das Portlock gehalten wird, bleibt er gültig. */
static inline int labor_alarm_setzen(struct eb_port *p, struct eventfd_ctx *alarm)
{
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&p->lock, flags);
	if (p->dead || !p->labor.modus)
		ret = p->dead ? -ENODEV : -ENOTTY;
	else if (p->labor.alarm)
		ret = -EBUSY;
	else {
		p->labor.alarm = alarm;
		/* Empfang kann schon zwischen TG_MODUS und TG_ALARM ausfallen. */
		if (p->labor.alarm_offen) {
			p->labor.alarm_offen = false;
			eventfd_signal(alarm);
		}
	}
	spin_unlock_irqrestore(&p->lock, flags);
	return ret;
}

static int labor_alarm_fd(struct eb_port *p, int __user *src)
{
	struct eventfd_ctx *alarm;
	int fd, ret;

	if (get_user(fd, src))
		return -EFAULT;
	alarm = eventfd_ctx_fdget(fd);
	if (IS_ERR(alarm))
		return PTR_ERR(alarm);
	ret = labor_alarm_setzen(p, alarm);
	if (ret)
		eventfd_ctx_put(alarm);
	return ret;
}

static void labor_alarm(struct labor *l)
{
	if (l->alarm)
		eventfd_signal(l->alarm);
	else
		l->alarm_offen = true;
}

static void labor_schliessen(struct eb_port *p)
{
	struct eventfd_ctx *alarm;
	unsigned long flags;

	spin_lock_irqsave(&p->lock, flags);
	if (!p->dead)
		eb_stop(p);
	alarm = p->labor.alarm;
	p->labor.alarm = NULL;
	p->opened = false;
	p->labor.schliesst = true;
	p->labor.modus = false;
	spin_unlock_irqrestore(&p->lock, flags);
	if (alarm) {
		eventfd_signal(alarm);
		eventfd_ctx_put(alarm);
	}
	/* Ein noch laufender Callback benötigt ggf. erst den Portlock.
	 * Bis er beendet ist, muss eb_open weiterhin EBUSY liefern. */
	hrtimer_cancel(&p->labor.timer);
	spin_lock_irqsave(&p->lock, flags);
	labor_leeren(&p->labor);
	p->labor.schliesst = false;
	spin_unlock_irqrestore(&p->lock, flags);
}

static struct tg_paket *labor_eintrag(struct labor *l, unsigned int art, u64 zeit)
{
	struct tg_paket *e = &l->ring[(l->kopf + l->anzahl) % LABOR_RING];

	*e = (struct tg_paket){ .version = TG_VERSION, .art = art, .zeit_us = zeit };
	++l->anzahl;
	return e;
}

static bool labor_frei(const struct labor *l)
{
	return !l->kern.aktiv && !l->ergebnis && !l->stau &&
		l->anzahl < LABOR_RING - 2;
}

static inline __poll_t labor_poll(struct labor *l)
{
	__poll_t mask = l->anzahl ? EPOLLIN | EPOLLRDNORM : 0;

	if (labor_frei(l))
		mask |= EPOLLOUT | EPOLLWRNORM;
	return mask;
}

/* Für das Ergebnis bleibt immer ein Platz frei. Erst nach erfolgreichem
 * Auslesen darf der nächste Auftrag den Ergebnisplatz wiederverwenden. */
static void labor_fertig(struct labor *l)
{
	const struct tg_ergebnis *e = &l->kern.ergebnis;
	struct tg_paket *s;

	if (l->kern.aktiv || l->ergebnis || !e->id)
		return;
	l->qq_us = l->folge_us = 0;
	if (l->frei_bis_us && !e->tx_us)
		l->basis_us = 0;
	s = labor_eintrag(l, TG_ENDE, e->ende_us);
	s->id = e->id;
	s->tx_us = e->tx_us;
	s->antwort_us = e->antwort_us;
	s->ack_us = e->ack_us;
	s->syn_us = e->syn_us;
	s->fehler = e->fehler;
	s->abschluss = e->abschluss;
	if (e->gueltig) {
		s->flags |= TG_GUELTIG;
		s->n = e->n;
		memcpy(s->daten, e->antwort, e->n);
	}
	if (e->bestaetigt)
		s->flags |= TG_QUITTIERT;
	l->ergebnis = true;
}

static bool labor_vor_qq(const struct labor *l)
{
	return l->frei_bis_us && l->kern.aktiv && !l->kern.ergebnis.tx_us;
}

/* Sowohl vor der Annahme als auch direkt vor QQ unter dem Portlock.
 * Eine neue Sitzung kann keinen wartenden alten Auftrag übernehmen. */
static bool labor_generation_ok(const struct labor *l, u64 generation)
{
	return l->ha_gebunden ? generation && generation == l->ha_generation : !generation;
}

static u64 labor_grenze(const struct labor *l)
{
	if (l->ha_gebunden && l->ha_bis_us < l->frei_bis_us)
		return l->ha_bis_us;
	return l->frei_bis_us;
}

/* Nur mit einer tatsächlichen RX-Marke planen. Nach einer Fremdfahrt
 * kann das Abschluss-SYN schon ein Zeichen später eintreffen. Der
 * nächste IRQ verschiebt die Fenster, auch wenn sein SYN zu alt war.
 * Rückgabe: frühester Probenzeitpunkt ab 'ab', null ohne Fenster. */
static u64 labor_probe_ab(const struct labor *l, u64 ab)
{
	u64 rx = l->anker_us, beginn;

	if (!l->fenster_us)
		return ab;
	if (!rx || ab < rx)
		return 0;
	if (!l->anker_syn && ab < rx + 20000)
		return ab < rx + 3800 ? rx + 3800 : ab;
	if (ab >= rx + 100000)
		return 0;
	/* Vergleich mit einer Pause zwischen normalem und langem SYN. */
	if (l->geteilt && ab >= rx + 50000 && ab < rx + 88000)
		return rx + 88000;
	beginn = rx + l->fenster_us - l->vorlauf_us;
	return ab < beginn ? beginn : ab;
}

/* OSI I/II §§6.3, 10.8. Ganzzahlige Modellzeit, nominaler Takt,
 * tV < 59,93 µs. Bezug ist die fallende Busflanke, nie der RX-IRQ.
 * Die Flanke liegt zwischen start und start+unsicherheit. Auch der
 * längste Weg von der letzten Prüfung bis zur Busflanke muss passen.
 * Einmal vor dem zugehörigen RX unter demselben Portlock aufrufen. */
enum { LABOR_TZ_MIN = 4300, LABOR_TV_MAX = 59 };
static inline void labor_syn_start(struct labor *l, u64 start,
				   unsigned int unsicherheit, unsigned int bis_tx)
{
	l->syn_ab = l->syn_bis = 0;
	if (!start || start > (u64)KTIME_MAX / NSEC_PER_USEC - LABOR_TZ_MIN - LABOR_TV_MAX ||
	    unsicherheit > LABOR_TV_MAX || bis_tx > LABOR_TV_MAX - unsicherheit)
		return;
	l->syn_ab = start + LABOR_TZ_MIN + unsicherheit;
	l->syn_bis = start + LABOR_TZ_MIN + LABOR_TV_MAX - bis_tx;
}

/* Unmittelbar vor DR, nach optionaler Diagnose. Das Portlock schützt
 * gegen den Timer und Widerrufe, nicht gegen die laufende UART oder Uhr. */
static inline int labor_vor_dr(struct eb_port *p)
{
	struct labor *l = &p->labor;
	struct tg *t = &l->kern;
	bool qq = t->phase == TG_BEFEHL && !t->pos;
	unsigned int fr = eb_in(p, UART01x_FR);
	u64 jetzt = eb_mono_us();

	if (qq && l->qq_us && jetzt < l->qq_us && l->qq_us - jetzt <= 45) {
		while (jetzt < l->qq_us) {
			if (!(fr & UART01x_FR_RXFE) || (fr & UART01x_FR_TXFF))
				return -EBUSY;
			fr = eb_in(p, UART01x_FR);
			jetzt = eb_mono_us();
		}
	}
	if (qq && l->frei_bis_us &&
	    (l->gesperrt || !labor_generation_ok(l, l->auftrag_generation) ||
	     t->ergebnis.befehle != 1 || jetzt >= labor_grenze(l)))
		return -EACCES;
	if (jetzt >= t->limit_us)
		return -ETIMEDOUT;
	if (!(fr & UART01x_FR_RXFE))
		return -EBUSY;
	if (fr & UART01x_FR_TXFF)
		return -EAGAIN;
	if (qq && t->ergebnis.befehle == 1) {
		/* Nur die Leermarke VOR dem auslösenden RX gilt. Eine
		 * erneute Ausgabe nach NAK ist kein SYN-gestützter Start. */
		if (!l->qq_us || jetzt < l->qq_us || jetzt > l->qq_bis)
			return -ESTALE;
		if (l->syn_max_us && (!l->leer_us || l->leer_us > t->jetzt_us ||
		    jetzt < t->jetzt_us || jetzt - l->leer_us >= l->syn_max_us ||
		    labor_probe_ab(l, jetzt) != jetzt))
			return -ESTALE;
		tg_qq_start(t, jetzt);
	}
	if (t->phase == TG_SENDE_SYN)
		t->ergebnis.syn_us = jetzt;
	return 0;
}

/* Vor dem FR-Zugriff stempeln. Nach DR festgestellte Leere kann
 * frühestens dem nächsten Zeichen zugutekommen. Bei belegtem Register
 * bleibt der vorherige Stempel maßgeblich. Der IRQ nimmt die Proben
 * wieder auf, auch wenn durch weitere Zeichen noch kein QQ möglich war. */
static void labor_leerprobe(struct labor *l, u64 vorher, bool leer)
{
	if (!l->syn_max_us || !l->kern.aktiv || l->kern.phase != TG_WARTE_SYN)
		return;
	/* Für die Untergrenze erst NACH dem belegten FR stempeln.
	 * Nur die Obergrenze entscheidet über die Erlaubnis zum Senden. */
	l->voll_us = leer ? 0 : eb_mono_us();
	if (leer)
		l->leer_us = vorher;
	l->probe_us = leer && !l->kern.rest_syn ?
		labor_probe_ab(l, vorher + l->intervall_us) : 0;
}

static ktime_t labor_zeit(const struct labor *l)
{
	u64 limit = l->kern.limit_us;

	if (mess.suche && l->kern.phase == TG_WARTE_SYN && mess.suche < limit)
		limit = mess.suche;
	if (l->qq_us && l->qq_us - 45 < limit)
		limit = l->qq_us - 45;
	if (l->folge_us && l->folge_us < limit)
		limit = l->folge_us;
	if (labor_vor_qq(l) && labor_grenze(l) < limit)
		limit = labor_grenze(l);
	if (l->kern.phase == TG_WARTE_SYN && l->probe_us && l->probe_us < limit)
		limit = l->probe_us;
	return ns_to_ktime(limit * NSEC_PER_USEC);
}

/* Die Freigabe endet exklusiv. Ein verspäteter Timer darf einen zuvor
 * fälligen Widerruf nicht in eine spätere Auftragsfrist umdeuten. */
static void labor_widerruf(struct labor *l, u64 jetzt)
{
	struct tg *t = &l->kern;

	tg_abbruch(t, t->ergebnis.id, jetzt);
	if (!t->ergebnis.tx_us && jetzt >= labor_grenze(l) && labor_grenze(l) <= t->frist_us)
		t->ergebnis.fehler = TG_ABBRUCH;
}

/* Derselbe letzte Guard-, UART- und Zeitcheck im IRQ und im Timer. */
static int labor_ausgabe(struct eb_port *p, int tx, u64 jetzt)
{
	struct labor *l = &p->labor;
	struct tg *t = &l->kern;
	int rc = eb_send(p, tx, jetzt);

	l->vorlauf_us = 0;
	l->qq_us = l->folge_us = 0;
	if (rc) {
		u64 ende = eb_mono_us();

		if (t->phase == TG_SENDE_SYN) {
			t->ergebnis.syn_us = 0;
			t->ergebnis.abschluss = rc == -EBUSY ? TG_OFFEN : TG_FEHLT;
		}
		if (t->phase == TG_BEFEHL && !t->pos && t->ergebnis.befehle == 1)
			t->ergebnis.tx_us = 0;
		if (rc == -EACCES) {
			labor_widerruf(l, ende);
		} else if (rc == -ESTALE) {
			/* Die verspätete Marke würde das nächste Fenster nach
			 * hinten verschieben. Nur dessen Beginn um höchstens
			 * 6 ms vorziehen. Weiter eine neue Leerprobe verlangen. */
			if (l->fenster_us && l->leer_us && jetzt >= l->leer_us) {
				u64 alter = jetzt - l->leer_us;

				l->vorlauf_us = alter < 6000 ? (unsigned int)alter : 6000;
			}
			if (l->qq_bis)
				mess.spaet++;
			tg_syn_auslassen(t, ende);
		} else if (rc == -EBUSY) {
			/* Wie tg_rx_puffer. Das neue Zeichen gehört dem nächsten IRQ. */
			tg_bus_belegt(t, ende);
		} else {
			tg_verlust(t, ende);
			if (rc != -ETIMEDOUT)
				labor_alarm(l);
		}
	}
	return rc;
}


static enum hrtimer_restart labor_frist(struct hrtimer *timer)
{
	struct labor *l = container_of(timer, struct labor, timer);
	struct eb_port *p = container_of(l, struct eb_port, labor);
	unsigned long flags;
	enum hrtimer_restart ret = HRTIMER_NORESTART;
	bool wecken = false;

	spin_lock_irqsave(&p->lock, flags);
	if (!p->dead && l->modus && l->kern.aktiv) {
		u64 jetzt = eb_mono_us();

		if (labor_vor_qq(l) && jetzt >= labor_grenze(l))
			labor_widerruf(l, jetzt);
		else
			tg_tick(&l->kern, jetzt);
		if (l->kern.aktiv && l->folge_us && jetzt >= l->folge_us)
			labor_ausgabe(p, l->kern.echo, jetzt);
		if (mess.suche && jetzt >= mess.suche)
			direkt_suche(l, jetzt);
		if (l->kern.aktiv && l->qq_us && jetzt + 45 >= l->qq_us) {
			int rc = labor_ausgabe(p, l->kern.echo, jetzt);
			(void)rc;
		}
		if (l->kern.aktiv) {
			/* Versäumte Leerproben nie rückwirkend nachholen. */
			if (l->kern.phase == TG_WARTE_SYN && l->probe_us && jetzt >= l->probe_us) {
				l->probe_us = labor_probe_ab(l, jetzt);
				if (l->probe_us == jetzt) {
					labor_leerprobe(l, jetzt, eb_in(p, UART01x_FR) & UART01x_FR_RXFE);
				}
			}
			/* Ein IRQ hat die Frist ggf. bereits weitergeschoben. */
#ifdef CONFIG_SMP
			/* Auf einem anderen Kern kann er den Timer dabei schon
			 * neu eingereiht haben. Dann ist set_expires unzulässig. */
			hrtimer_start(timer, labor_zeit(l), HRTIMER_MODE_ABS);
#else
			hrtimer_set_expires(timer, labor_zeit(l));
			ret = HRTIMER_RESTART;
#endif
		} else {
			labor_fertig(l);
			wecken = true;
		}
	}
	spin_unlock_irqrestore(&p->lock, flags);
	if (wecken)
		wake_up_interruptible_poll(&p->wait, EPOLLIN | EPOLLRDNORM);
	return ret;
}

static bool labor_eigen(const struct tg *t, u8 byte)
{
	if (!t->aktiv || t->phase == TG_WARTE_SYN)
		return false;
	if (t->phase == TG_BEFEHL && t->pos == 0 && t->ergebnis.befehle == 1)
		return byte == t->echo;
	return byte != 0xaa || t->phase == TG_SENDE_SYN;
}


static void labor_rx_ab(struct eb_port *p, u64 jetzt, u8 byte, bool da, bool fehler,
			u64 zeichenende)
{
	struct labor *l = &p->labor;
	struct tg *t = &l->kern;
	struct tg_paket *e;
	bool mehr;
	u64 ab = l->syn_ab, bis = l->syn_bis;
	int tx, rc = 0;

	l->syn_ab = l->syn_bis = 0;
	if (ab && ab - LABOR_TZ_MIN > jetzt)
		ab = bis = 0;
	if (l->folge_us) {
		/* Noch nicht ausgegeben, ein neues Zeichen ist kein Echo. */
		l->folge_us = 0;
		tg_bus_belegt(t, jetzt);
	}
	if (l->qq_us) {
		/* Ein weiteres Zeichen vor dem Termin ist kein eigenes Echo. */
		l->qq_us = 0;
		tg_syn_auslassen(t, jetzt);
	}

	/* 126 RX, eine Verlustmarke, ein Abschluss. Bis die Marke abgeholt
	 * wurde bleibt der gesamte Ausfall genau eine Lücke im RX-Strom. */
	if (l->stau)
		return;
	if (!da || l->anzahl >= LABOR_RING - 2) {
		l->anker_us = l->basis_us = 0;
		labor_eintrag(l, TG_LUECKE, jetzt);
		labor_alarm(l);
		l->stau = true;
		if (da)
			p->stats.buffer_overflows++;
		if (labor_vor_qq(l))
			labor_widerruf(l, jetzt);
		else
			tg_verlust(t, jetzt);
		labor_fertig(l);
		return;
	}
	e = labor_eintrag(l, TG_RX, jetzt);
	e->n = 1;
	e->daten[0] = byte;
	if (fehler) {
		e->flags |= TG_RX_FEHLER;
		labor_alarm(l);
	}
	/* Nur störungsfreie SYN sind eine Basis. Weitere SYN während der
	 * Arbitrierung verlängern die einmal erteilte Freigabe nicht. */
	l->basis_us = !fehler && byte == 0xaa ? jetzt : 0;
	if (labor_vor_qq(l) && (!l->basis_us || jetzt >= labor_grenze(l)))
		labor_widerruf(l, jetzt);
	tg_tick(t, jetzt);
	if (labor_eigen(t, byte)) {
		e->id = t->ergebnis.id;
		e->flags |= TG_EIGEN;
	}
	mehr = !(eb_in(p, UART01x_FR) & UART01x_FR_RXFE);
	tx = mehr ? tg_rx_puffer(t, jetzt, byte, fehler) : tg_rx(t, jetzt, byte, fehler);
	if (!fehler && byte == 0xaa && t->rest_syn)
		e->flags |= TG_SYN_GESPERRT;
	if (tx < 0) {
		l->vorlauf_us = 0;
	} else {
		if (t->phase == TG_BEFEHL && !t->pos) {
			l->basis_us = 0;
			if (t->ergebnis.befehle == 1) {
				l->qq_us = ab;
				l->qq_bis = bis;
				if (ab > jetzt) {
					t->ergebnis.tx_us = 0; /* Noch widerrufbar. */
					t->limit_us = t->frist_us; /* Noch kein Echo erwartet. */
				}
			}
		}
		if (zeichenende > jetzt && !(t->phase == TG_BEFEHL && !t->pos &&
					      t->ergebnis.befehle == 1)) {
			l->folge_us = zeichenende;
			if (t->phase == TG_SENDE_SYN)
				t->ergebnis.syn_us = 0;
		} else if (l->qq_us <= jetzt) {
			rc = labor_ausgabe(p, tx, jetzt);
		}
	}
	(void)rc;
	/* Erst nach der Entscheidung über das aktuelle Zeichen neu planen.
	 * Der Zeitanker ist unabhängig von der verbrauchbaren Schreibbasis. */
	if (l->fenster_us) {
		l->anker_us = fehler || mehr ? 0 : jetzt;
		l->anker_syn = byte == 0xaa;
	}
	labor_leerprobe(l, jetzt, !mehr);
	if (t->aktiv)
		hrtimer_start(&l->timer, labor_zeit(l), HRTIMER_MODE_ABS);
	else
		labor_fertig(l);
}

static void labor_rx(struct eb_port *p, u64 jetzt, u8 byte, bool da, bool fehler)
{
	labor_rx_ab(p, jetzt, byte, da, fehler, 0);
}

static long labor_modus(struct eb_port *p)
{
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&p->lock, flags);
	if (p->dead)
		ret = -ENODEV;
	else if (p->labor.modus || !kfifo_is_empty(&p->rx) ||
		 (eb_in(p, UART01x_FR) & UART01x_FR_BUSY) ||
		 !(eb_in(p, UART01x_FR) & UART01x_FR_RXFE))
		ret = -EBUSY;
	else {
		p->labor.modus = true;
	}
	spin_unlock_irqrestore(&p->lock, flags);
	if (!ret)
		wake_up_interruptible(&p->wait);
	return ret;
}

/* Synchroner lokaler Widerruf unter demselben Lock wie die QQ-Ausgabe.
 * Auch verzögert eintreffende Aufträge bis zum Schließen sperren.
 * -EALREADY bedeutet: Diese Fahrt hat schon begonnen. */
static int labor_sperre_unter_lock(struct labor *l, u64 jetzt)
{
	l->basis_us = 0;
	if (labor_vor_qq(l)) {
		labor_widerruf(l, jetzt);
		labor_fertig(l);
	} else if (l->frei_bis_us && l->kern.aktiv) {
		return -EALREADY;
	}
	return 0;
}

static inline int labor_sperren(struct eb_port *p)
{
	struct labor *l = &p->labor;
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&p->lock, flags);
	if (p->dead || !l->modus) {
		ret = p->dead ? -ENODEV : -ENOTTY;
	} else {
		l->gesperrt = true;
		ret = labor_sperre_unter_lock(l, eb_mono_us());
	}
	spin_unlock_irqrestore(&p->lock, flags);
	wake_up_interruptible(&p->wait);
	return ret;
}

static inline ssize_t labor_schreiben(struct eb_port *p, const char __user *src, size_t count)
{
	struct labor *l = &p->labor;
	struct tg_paket q;
	unsigned long flags;
	u64 jetzt;
	int ret;

	if (count != sizeof(q))
		return -EMSGSIZE;
	if (copy_from_user(&q, src, count))
		return -EFAULT;
	if (!direkt_lesen(&q))
		return -EACCES;
	if (!tg_paket_ok(&q))
		return -EINVAL;
	spin_lock_irqsave(&p->lock, flags);
	jetzt = eb_mono_us();
	if (p->dead)
		ret = -ENODEV;
	else if (q.art == TG_STOPP && l->kern.aktiv && l->frei_bis_us && !labor_vor_qq(l))
		ret = -ENOENT; /* QQ hat den Port bereits verlassen. */
	else if (q.art == TG_STOPP) {
		ret = tg_auftrag(&l->kern, &q, jetzt) ? TG_PAKET_SIZE : -ENOENT;
		labor_fertig(l);
	} else if (q.n < 5 || q.n != 5u + q.daten[4])
		ret = -EINVAL;
	else if (q.frist_us <= jetzt)
		ret = -ETIMEDOUT;
	else if (!labor_frei(l) || !(eb_in(p, UART01x_FR) & UART01x_FR_RXFE))
		ret = -EAGAIN;
	else if (tg_geschuetzt(&q) && (l->gesperrt || !labor_generation_ok(l, q.ha_generation) ||
		 l->anzahl || !q.zeit_us || q.zeit_us != l->basis_us ||
		 (l->ha_gebunden && (jetzt >= l->ha_bis_us || q.zeit_us <= l->ha_ab_us)) ||
		 q.antwort_us < q.zeit_us || q.antwort_us > jetzt || jetzt - q.zeit_us >= TG_FREI_US))
		ret = -EACCES;
	else if (!tg_auftrag(&l->kern, &q, jetzt))
		ret = -EINVAL;
	else {
		l->frei_bis_us = tg_geschuetzt(&q) ? q.zeit_us + TG_FREI_US : 0;
		l->auftrag_generation = q.ha_generation;
		if (l->frei_bis_us)
			l->basis_us = 0; /* Das SYN ist auch bei Stopp verbraucht. */
		/* Bei der Annahme war FR nach dem Zeitstempel leer. */
		labor_leerprobe(l, jetzt, true);
		hrtimer_start(&l->timer, labor_zeit(l), HRTIMER_MODE_ABS);
		ret = sizeof(q);
	}
	spin_unlock_irqrestore(&p->lock, flags);
	if (q.art == TG_STOPP)
		wake_up_interruptible(&p->wait);
	return ret;
}

static ssize_t labor_lesen(struct file *file, char __user *dst, size_t count)
{
	struct eb_port *p = file->private_data;
	struct labor *l = &p->labor;
	unsigned int kopf, art, n;
	size_t bytes, erster;
	unsigned long flags;
	int ret;

	if (count < TG_PAKET_SIZE)
		return -EMSGSIZE;
	for (;;) {
		if (READ_ONCE(p->dead))
			return -ENODEV;
		if (!READ_ONCE(l->anzahl)) {
			if (file->f_flags & O_NONBLOCK)
				return -EAGAIN;
			ret = wait_event_interruptible(p->wait, READ_ONCE(p->dead) ||
						       READ_ONCE(l->anzahl));
			if (ret)
				return ret;
		}
		ret = mutex_lock_interruptible(&l->lesen);
		if (ret)
			return ret;
		spin_lock_irqsave(&p->lock, flags);
		if (!l->anzahl || p->dead) {
			spin_unlock_irqrestore(&p->lock, flags);
			mutex_unlock(&l->lesen);
			continue;
		}
		/* Die Leser-Mutex reserviert den Kopf bis zum erfolgreichen Kopieren.
		 * IRQ und Timer hängen nur hinten an. Der Ring wächst während der
		 * Kopie ggf. weiter, aber ein read wartet nie auf weitere RX. */
		kopf = l->kopf;
		art = l->ring[kopf].art;
		n = 1;
		if (art == TG_RX) {
			while (n < TG_RX_BLOCK && n < l->anzahl && n < count / TG_PAKET_SIZE &&
			       l->ring[(kopf + n) % LABOR_RING].art == TG_RX)
				++n;
		}
		spin_unlock_irqrestore(&p->lock, flags);
		bytes = n * TG_PAKET_SIZE;
		erster = (LABOR_RING - kopf) * TG_PAKET_SIZE;
		if (erster > bytes)
			erster = bytes;
		if (copy_to_user(dst, &l->ring[kopf], erster) ||
		    (bytes > erster && copy_to_user(dst + erster, l->ring, bytes - erster))) {
			mutex_unlock(&l->lesen);
			return -EFAULT;
		}
		spin_lock_irqsave(&p->lock, flags);
		if (art == TG_ENDE) {
			l->ergebnis = false;
			l->kern.ergebnis.id = 0;
		}
		if (art == TG_LUECKE)
			l->stau = false;
		l->kopf = (kopf + n) % LABOR_RING;
		l->anzahl -= n;
		spin_unlock_irqrestore(&p->lock, flags);
		mutex_unlock(&l->lesen);
		wake_up_interruptible_poll(&p->wait, EPOLLOUT | EPOLLWRNORM);
		return bytes;
	}
}
#endif
