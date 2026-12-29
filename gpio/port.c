// SPDX-License-Identifier: GPL-3.0-or-later
/* GPIO15-Telegrammport. Empfang über Flanken, Senden über den PL011. */
#include <linux/fs.h>
#include <linux/hrtimer.h>
#include <linux/kfifo.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/poll.h>
#include "telegramm.h"
#include "paket.h"
#include "treiber.h"

struct eb_port {
	struct labor labor;
	spinlock_t lock;
	wait_queue_head_t wait;
	bool opened, dead;
	DECLARE_KFIFO(rx, u8, 2);
	struct { unsigned int buffer_overflows; } stats;
};
static struct eb_port port;
static spinlock_t *const gpio_lock = &port.lock;
#include "leitung.h"

#include "ausgang.h"
#define LABOR_FUNKTIONEN
#include "treiber.h"
#include "telegramm_rx.h"

/* Zähler seit dem Laden des Moduls. last ist die Nummer in enum
 * gpio_grund, us und late_us gehören zur letzten Lücke. */
static int luecken_status(char *buf, const struct kernel_param *kp)
{
	unsigned long flags;
	struct gpio_luecken s;

	spin_lock_irqsave(&port.lock, flags);
	s = luecken;
	spin_unlock_irqrestore(&port.lock, flags);
	return sysfs_emit(buf, "gap_edge=%u gap_missed=%u gap_short=%u gap_timer=%u gap_low=%u gap_pin=%u gap_ring=%u gap_wait=%u gap_own=%u gap_last=%u gap_us=%llu gap_late_us=%llu\n",
		s.zahl[GPIO_FLANKE], s.zahl[GPIO_DOPPELT], s.zahl[GPIO_KURZ],
		s.zahl[GPIO_TIMER], s.zahl[GPIO_LOW], s.zahl[GPIO_PIN],
		s.zahl[GPIO_RING], s.wartend, s.eigen, s.grund, s.zeit_us, s.spaet_us);
}
static const struct kernel_param_ops luecken_ops = { .get = luecken_status };
module_param_cb(gaps, &luecken_ops, NULL, 0400);

static void eingang(bool flanke)
{
	u64 vorher = rx.termin_ns, ns = ktime_get_ns();
	bool fertig;

	fertig = gpio_tg_eingang(&port, &rx, ns, flanke, gpiod_get_raw_value(rx_pin));
	if (rx.termin_ns && vorher != rx.termin_ns)
		hrtimer_start(&timer, ns_to_ktime(rx.termin_ns), HRTIMER_MODE_ABS);
	if (fertig)
		wake_up_interruptible_poll(&port.wait, EPOLLIN | EPOLLRDNORM);
}

static int tg_open(struct inode *inode, struct file *file)
{
	unsigned long flags;
	int rc;

	if ((file->f_mode & FMODE_WRITE) && !gpio_budget())
		return -ERANGE;
	spin_lock_irqsave(&port.lock, flags);
	if (port.opened || port.labor.schliesst) {
		spin_unlock_irqrestore(&port.lock, flags);
		return -EBUSY;
	}
	port.opened = true;
	spin_unlock_irqrestore(&port.lock, flags);
	if (file->f_mode & FMODE_WRITE) {
		rc = tx_start();
		if (rc) {
			labor_schliessen(&port);
			return rc;
		}
	}
	rc = leitung_start();
	if (rc) {
		labor_schliessen(&port);
		return rc;
	}
	file->private_data = &port;
	return 0;
}

static int tg_release(struct inode *inode, struct file *file)
{
	unsigned long flags;

	/* Bis labor_schliessen bleibt der Port exklusiv. Weder Timer
	 * noch IRQ dürfen während der Pinfreigabe ein Zeichen starten. */
	spin_lock_irqsave(&port.lock, flags);
	port.labor.modus = false;
	spin_unlock_irqrestore(&port.lock, flags);
	leitung_ende();
	labor_schliessen(&port);
	return 0;
}

static long tg_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case TG_MODUS:
		return labor_modus(&port);
	case TG_ALARM:
		return labor_alarm_fd(&port, (int __user *)arg);
	case TG_SPERREN:
		return labor_sperren(&port);
	default:
		return -ENOTTY;
	}
}

static ssize_t tg_read(struct file *file, char __user *dst, size_t count, loff_t *off)
{
	if (!READ_ONCE(port.labor.modus))
		return -ENOTTY;
	return labor_lesen(file, dst, count);
}

static ssize_t tg_write(struct file *file, const char __user *src, size_t count, loff_t *off)
{
	if (!READ_ONCE(port.labor.modus))
		return -ENOTTY;
	return labor_schreiben(&port, src, count);
}

static __poll_t tg_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &port.wait, wait);
	if (file->f_mode & FMODE_WRITE) {
		unsigned long flags;
		__poll_t mask;

		spin_lock_irqsave(&port.lock, flags);
		mask = labor_poll(&port.labor);
		spin_unlock_irqrestore(&port.lock, flags);
		return mask;
	}
	return READ_ONCE(port.labor.anzahl) ? EPOLLIN | EPOLLRDNORM : 0;
}

static const struct file_operations ops = {
	.owner = THIS_MODULE, .open = tg_open, .release = tg_release,
	.write = tg_write,
	.read = tg_read, .poll = tg_poll, .unlocked_ioctl = tg_ioctl,
};
static struct miscdevice geraet = {
	.minor = MISC_DYNAMIC_MINOR, .name = "ttyebus_gpio", .fops = &ops,
	.mode = 0600,
};

static int __init tg_init(void)
{
	int rc;

	spin_lock_init(&port.lock);
	init_waitqueue_head(&port.wait);
	INIT_KFIFO(port.rx);
	mutex_init(&port.labor.lesen);
	hrtimer_setup(&port.labor.timer, labor_frist, CLOCK_MONOTONIC, HRTIMER_MODE_ABS);
	rc = misc_register(&geraet);
	if (!rc && gpio_budget()) {
		rc = tx_registrieren();
		if (rc)
			misc_deregister(&geraet);
	}
	return rc;
}
static void __exit tg_exit(void)
{
	misc_deregister(&geraet);
	if (gpio_budget())
		tx_abmelden();
}
module_init(tg_init);
module_exit(tg_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("ttyebus GPIO15 Telegrammmodus mit PL011 TX");
MODULE_VERSION("0.3-gpio-tg");
