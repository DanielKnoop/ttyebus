/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GPIO15 für beide Empfangsbauten. Erst IRQ abmelden, dann den letzten
 * Stopbit-Timer abwarten, bevor der Besitzer seinen Zustand zurücksetzt. */
#include <linux/gpio.h>
#include <linux/gpio/driver.h>
#include <linux/hrtimer.h>
#include <linux/interrupt.h>
#include <linux/of.h>
#include "empfang.h"

/* Der v6-Kernel des Zero W kennt nur einen Kern. Der v7-Bau gilt allein
 * für den Zero 2 W. Andere Modelle sind nicht vorgesehen. */
#ifdef CONFIG_SMP
#define GPIO_MODELL "raspberrypi,model-zero-2-w"
#else
#define GPIO_MODELL "raspberrypi,model-zero-w"
#endif

static struct gpio_desc *rx_pin;
static int irq;
static struct hrtimer timer;
static struct gpio_rx rx;

static void eingang(bool flanke);

static irqreturn_t wechsel(int nr, void *arg)
{
	unsigned long flags;

	spin_lock_irqsave(gpio_lock, flags);
	eingang(true);
	spin_unlock_irqrestore(gpio_lock, flags);
	return IRQ_HANDLED;
}

static enum hrtimer_restart stoppbit(struct hrtimer *t)
{
	unsigned long flags;

	spin_lock_irqsave(gpio_lock, flags);
	eingang(false);
	spin_unlock_irqrestore(gpio_lock, flags);
	return HRTIMER_NORESTART;
}

static int leitung_start(void)
{
	struct gpio_device *chip;
	int rc;

	if (!of_machine_is_compatible(GPIO_MODELL))
		return -ENODEV;
	chip = gpio_device_find_by_label("pinctrl-bcm2835");
	if (!chip)
		return -ENODEV;
	rx_pin = gpio_device_get_desc(chip, 15);
	rc = IS_ERR(rx_pin) ? PTR_ERR(rx_pin) :
		gpio_request_one(desc_to_gpio(rx_pin), GPIOF_IN, "ttyebus-rx");
	gpio_device_put(chip);
	if (rc)
		return rc;
	irq = gpiod_to_irq(rx_pin);
	if (irq < 0 || gpiod_cansleep(rx_pin)) {
		rc = irq < 0 ? irq : -EINVAL;
		goto pin;
	}
	hrtimer_setup(&timer, stoppbit, CLOCK_MONOTONIC, HRTIMER_MODE_ABS);
	rc = request_irq(irq, wechsel, IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
			 "ttyebus-rx", &rx);
	if (!rc)
		return 0;
pin:
	gpio_free(desc_to_gpio(rx_pin));
	return rc;
}

static void leitung_ende(void)
{
	free_irq(irq, &rx);
	hrtimer_cancel(&timer);
	gpio_free(desc_to_gpio(rx_pin));
}
