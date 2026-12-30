/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GPIO15 empfängt. Der PL011 taktet ausschließlich GPIO14.
 * Die Datei mit dem Portlock ist der einzige Schreiber. */
#ifndef TTYEBUS_GPIO_AUSGANG_H
#define TTYEBUS_GPIO_AUSGANG_H

static bool tx_aktiv;

#include <linux/amba/serial.h>
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>

static void __iomem *tx_base;
static u64 eb_mono_us(void) { return div_u64(ktime_get_ns(), NSEC_PER_USEC); }
#include <linux/of_address.h>
static void __iomem *gplev;
static int tx_pegel(void)
{
	/* Ohne Sendefreigabe wird kein Register eingebunden. Lesen geht trotzdem. */
	return gplev ? !!(readl(gplev) & BIT(15)) : gpiod_get_raw_value(rx_pin);
}
static unsigned int tx_status(void) { return readl(tx_base + UART01x_FR); }
static void tx_daten(u8 b) { writel(b, tx_base + UART01x_DR); }

/* Eigener Overlay, kein Zugriff über feste Adressen. Der normale
 * ttyebus-Knoten verwendet beide Pins und passt hier ausdrücklich nicht. */
static int tx_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np;
	struct pinctrl *pins;
	struct pinctrl_state *tx;
	struct clk *clk;
	void __iomem *base;
	unsigned long flags;
	int rc;

	if (!of_machine_is_compatible("raspberrypi,model-zero-w") ||
	    !of_device_is_compatible(dev->of_node, "ebus,ttyebus-gpio-tx") ||
	    of_get_available_child_count(dev->of_node))
		return -ENODEV;
	np = of_find_node_by_path("uart0");
	rc = np == dev->of_node ? 0 : -ENODEV;
	of_node_put(np);
	if (rc)
		return rc;
	np = of_find_node_by_path("uart1");
	rc = !np || of_device_is_available(np) ? -EBUSY : 0;
	of_node_put(np);
	if (rc)
		return rc;

	/* Nur GPLEV0 lesen, Pinbesitz bleibt beim IRQ. */
	{
		struct resource res;

		np = of_find_compatible_node(NULL, NULL, "brcm,bcm2835-gpio");
		if (np && !of_address_to_resource(np, 0, &res) && resource_size(&res) >= 0x38)
			gplev = devm_ioremap(dev, res.start + 0x34, 4);
		of_node_put(np);
		if (!gplev)
			return -ENODEV;
	}
	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);
	clk = devm_clk_get_enabled(dev, "apb_pclk");
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	clk = devm_clk_get_enabled(dev, "uartclk");
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	if (clk_get_rate(clk) != 48000000)
		return -EINVAL;
	pins = devm_pinctrl_get(dev);
	if (IS_ERR(pins))
		return PTR_ERR(pins);
	tx = pinctrl_lookup_state(pins, "tx");
	if (IS_ERR(tx))
		return PTR_ERR(tx);

	/* Keine alten Daten starten. 48 MHz / (16 * 1250) = 2400 Baud.
	 * Erst den leeren Sender einschalten, dann TX auf den Pin legen. */
	if ((readl(base + UART01x_FR) & (UART01x_FR_BUSY | UART011_FR_TXFE)) !=
	    UART011_FR_TXFE)
		return -EBUSY;
	writel(0, base + UART011_IMSC);
	writel(0, base + UART011_CR);
	writel(0, base + UART011_DMACR);
	writel(1250, base + UART011_IBRD);
	writel(0, base + UART011_FBRD);
	writel(UART01x_LCRH_WLEN_8, base + UART011_LCRH);
	writel(0x7ff, base + UART011_ICR);
	writel(UART01x_CR_UARTEN | UART011_CR_TXE, base + UART011_CR);
	rc = -EIO;
	if (readl(base + UART011_CR) == (UART01x_CR_UARTEN | UART011_CR_TXE))
		rc = pinctrl_select_state(pins, tx);
	if (rc) {
		writel(0, base + UART011_CR);
		return rc;
	}
	spin_lock_irqsave(&port.lock, flags);
	tx_base = base;
	spin_unlock_irqrestore(&port.lock, flags);
	return 0;
}

static void tx_remove(struct platform_device *pdev)
{
	void __iomem *base;
	unsigned long flags;
	unsigned int fr;

	spin_lock_irqsave(&port.lock, flags);
	tx_aktiv = false;
	base = tx_base;
	tx_base = NULL;
	spin_unlock_irqrestore(&port.lock, flags);

	/* Keine neuen Zugriffe. Ein begonnenes Zeichen noch abschließen. */
	if (readl_poll_timeout(base + UART01x_FR, fr, !(fr & UART01x_FR_BUSY), 50, 6000))
		dev_warn(&pdev->dev, "TX beim Abmelden belegt\n");
	pinctrl_select_default_state(&pdev->dev);
	writel(0, base + UART011_CR);
}

static const struct of_device_id tx_ids[] = {
	{ .compatible = "ebus,ttyebus-gpio-tx" }, {}
};
static struct platform_driver tx_treiber = {
	.driver = {
		.name = "ttyebus-gpio-tx",
		.of_match_table = tx_ids,
		.suppress_bind_attrs = true,
	},
	.probe = tx_probe,
	.remove = tx_remove,
};
static int tx_registrieren(void) { return platform_driver_register(&tx_treiber); }
static void tx_abmelden(void) { platform_driver_unregister(&tx_treiber); }

#include "direkt.h"
static int tx_start(void)
{
	unsigned long flags;
	int rc = 0;

	spin_lock_irqsave(&port.lock, flags);
	if (!tx_base)
		rc = -ENODEV;
	else if (tx_aktiv || (tx_status() & (UART01x_FR_BUSY | UART01x_FR_TXFF)))
		rc = -EBUSY;
	else
		tx_aktiv = true;
	spin_unlock_irqrestore(&port.lock, flags);
	return rc;
}

static void eb_stop(struct eb_port *p)
{
	(void)p;
	tx_aktiv = false;
	mess.suche = mess.low = mess.zugeordnet = 0;
	rx = (struct gpio_rx){0};
}

/* Nur FR wird vom Telegrammkern abgefragt. BUSY auch bei freiem
 * Halteregister als voll melden. Kein Zeichen darf vorgepuffert werden.
 * Den RX-Pegel zuletzt, direkt vor der Zeitprüfung in labor_vor_dr lesen. */
static unsigned int eb_in(struct eb_port *p, unsigned int reg)
{
	unsigned int fr = tx_aktiv ? tx_status() & (UART01x_FR_BUSY | UART01x_FR_TXFF) : 0;

	(void)p;
	(void)reg;
	if (fr & UART01x_FR_BUSY)
		fr |= UART01x_FR_TXFF;
	if (!rx.termin_ns && tx_pegel() == 1)
		fr |= UART01x_FR_RXFE;
	return fr;
}

static int eb_send(struct eb_port *p, u8 b, u64 us)
{
	int rc;

	(void)us;
	if (!tx_aktiv)
		return -EROFS;
	rc = labor_vor_dr(p);
	if (!rc) {
		tx_daten(b);
		if (p->labor.qq_us)
			direkt_echo(p->labor.kern.ergebnis.tx_us);
	}
	return rc;
}
#endif
