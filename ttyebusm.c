// SPDX-License-Identifier: GPL-3.0-or-later
// ttyebus für Raspberry Pi Zero W, nach ttyebus 1.8 (C) 2017 Galileo53.
// Direkter ebusd-Transport mit festem 2400 8N1, kein allgemeines Terminal.
#include <linux/amba/serial.h>
#include <linux/clk.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kfifo.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/termios.h>
#include <linux/uaccess.h>

struct eb_port {
	struct miscdevice misc;
	struct kref refs;
	void __iomem *base;
	unsigned long rate;
	spinlock_t lock;
	wait_queue_head_t wait;
	DECLARE_KFIFO(rx, u8, 512);
	bool opened, dead, fault;
};

static inline unsigned int eb_in(struct eb_port *p, unsigned int reg)
{
	return readl(p->base + reg);
}

static inline void eb_out(struct eb_port *p, unsigned int reg, unsigned int value)
{
	writel(value, p->base + reg);
}

static inline bool eb_push(struct eb_port *p, unsigned char byte)
{
	return kfifo_put(&p->rx, byte);
}

#include "pl011.h"
#include "serial_mode.h"

static void eb_free(struct kref *refs)
{
	kfree(container_of(refs, struct eb_port, refs));
}

static void eb_put(void *data)
{
	struct eb_port *p = data;

	kref_put(&p->refs, eb_free);
}

static irqreturn_t eb_irq(int irq, void *data)
{
	struct eb_port *p = data;
	bool handled;

	spin_lock(&p->lock);
	handled = !p->dead && p->opened && eb_receive(p);
	spin_unlock(&p->lock);
	if (!handled)
		return IRQ_NONE;
	wake_up_interruptible_poll(&p->wait, EPOLLIN | EPOLLRDNORM | EPOLLERR);
	return IRQ_HANDLED;
}

static int eb_open(struct inode *inode, struct file *file)
{
	struct eb_port *p = container_of(file->private_data, struct eb_port, misc);
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&p->lock, flags);
	if (p->dead)
		ret = -ENODEV;
	else if (p->opened)
		ret = -EBUSY;
	else {
		kfifo_reset(&p->rx);
		p->fault = false;
		ret = eb_start(p, p->rate);
		if (!ret) {
			p->opened = true;
			kref_get(&p->refs);
			file->private_data = p;
		}
	}
	spin_unlock_irqrestore(&p->lock, flags);
	if (ret)
		return ret;
	return stream_open(inode, file);
}

static int eb_release(struct inode *inode, struct file *file)
{
	struct eb_port *p = file->private_data;
	unsigned long flags;

	spin_lock_irqsave(&p->lock, flags);
	if (!p->dead)
		eb_stop(p);
	p->opened = false;
	spin_unlock_irqrestore(&p->lock, flags);
	eb_put(p);
	return 0;
}

static bool eb_ready(struct eb_port *p)
{
	return READ_ONCE(p->dead) || READ_ONCE(p->fault) || !kfifo_is_empty(&p->rx);
}

static ssize_t eb_read(struct file *file, char __user *dst, size_t count, loff_t *off)
{
	struct eb_port *p = file->private_data;
	u8 data[64];
	unsigned long flags;
	int n;

	if (!count)
		return 0;
	for (;;) {
		spin_lock_irqsave(&p->lock, flags);
		if (p->dead)
			n = -ENODEV;
		else if (p->fault)
			n = -EIO;
		else
			n = kfifo_out(&p->rx, data, min(count, sizeof(data)));
		spin_unlock_irqrestore(&p->lock, flags);
		if (n < 0)
			return n;
		if (n)
			return copy_to_user(dst, data, n) ? -EFAULT : n;
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		n = wait_event_interruptible(p->wait, eb_ready(p));
		if (n)
			return n;
	}
}

static ssize_t eb_write(struct file *file, const char __user *src, size_t count, loff_t *off)
{
	struct eb_port *p = file->private_data;
	unsigned long flags;
	u8 byte;
	int ret;

	/* ebusd DirectDevice sendet genau ein Symbol und wartet auf dessen Echo. */
	if (!count)
		return 0;
	if (count != 1)
		return -EMSGSIZE;
	if (get_user(byte, src))
		return -EFAULT;
	spin_lock_irqsave(&p->lock, flags);
	ret = p->dead ? -ENODEV : p->fault ? -EIO : eb_send(p, byte);
	spin_unlock_irqrestore(&p->lock, flags);
	return ret ? ret : 1;
}

static __poll_t eb_poll(struct file *file, poll_table *wait)
{
	struct eb_port *p = file->private_data;
	unsigned long flags;
	__poll_t mask = 0;

	poll_wait(file, &p->wait, wait);
	spin_lock_irqsave(&p->lock, flags);
	if (p->dead)
		mask = EPOLLHUP | EPOLLERR;
	else if (p->fault)
		mask = EPOLLERR;
	else if (!kfifo_is_empty(&p->rx))
		mask = EPOLLIN | EPOLLRDNORM;
	spin_unlock_irqrestore(&p->lock, flags);
	return mask;
}

/* Linux-ABI für SerialTransport in ebusd 26.1. */
static long eb_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct eb_port *p = file->private_data;
	void __user *ptr = (void __user *)arg;
	struct termios t = { .c_cflag = B2400 | CS8 | CLOCAL | CREAD };
	unsigned long flags;
	int n;

	if (READ_ONCE(p->dead))
		return -ENODEV;
	switch (cmd) {
	case TCGETS:
		t.c_iflag = IGNPAR;
		t.c_cc[VMIN] = 1;
		return copy_to_user(ptr, &t, sizeof(t)) ? -EFAULT : 0;
	case TCSETS:
		if (copy_from_user(&t, ptr, sizeof(t)))
			return -EFAULT;
		return eb_valid_mode(&t) ? 0 : -EINVAL;
	case FIONREAD:
		spin_lock_irqsave(&p->lock, flags);
		n = kfifo_len(&p->rx);
		spin_unlock_irqrestore(&p->lock, flags);
		return put_user(n, (int __user *)ptr);
	case TCFLSH:
		if (arg != TCIFLUSH)
			return -EINVAL;
		spin_lock_irqsave(&p->lock, flags);
		kfifo_reset(&p->rx);
		p->fault = false;
		spin_unlock_irqrestore(&p->lock, flags);
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations eb_fops = {
	.owner = THIS_MODULE,
	.open = eb_open,
	.release = eb_release,
	.read = eb_read,
	.write = eb_write,
	.poll = eb_poll,
	.unlocked_ioctl = eb_ioctl,
};

static int eb_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *other;
	struct eb_port *p;
	struct clk *apb, *uart;
	int irq, ret;

	if (!of_machine_is_compatible("raspberrypi,model-zero-w") ||
	    !of_device_is_compatible(dev->of_node, "ebus,ttyebus-zero-w"))
		return -ENODEV;

	other = of_find_node_by_path("uart0");
	if (!other || other != dev->of_node) {
		of_node_put(other);
		return -ENODEV;
	}
	of_node_put(other);
	other = of_find_node_by_path("uart1");
	if (!other || of_device_is_available(other)) {
		of_node_put(other);
		return dev_err_probe(dev, -EBUSY, "UART1 muss deaktiviert sein\n");
	}
	of_node_put(other);
	if (of_get_available_child_count(dev->of_node))
		return dev_err_probe(dev, -EBUSY, "UART0 hat aktive Kinder\n");

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	kref_init(&p->refs);
	/* Als letzte Aktion nach Freigabe von IRQ, Takten und MMIO ausführen. */
	ret = devm_add_action_or_reset(dev, eb_put, p);
	if (ret)
		return ret;
	spin_lock_init(&p->lock);
	init_waitqueue_head(&p->wait);
	INIT_KFIFO(p->rx);
	p->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(p->base))
		return PTR_ERR(p->base);
	apb = devm_clk_get_enabled(dev, "apb_pclk");
	if (IS_ERR(apb))
		return dev_err_probe(dev, PTR_ERR(apb), "APB-Takt fehlt\n");
	uart = devm_clk_get_enabled(dev, "uartclk");
	if (IS_ERR(uart))
		return dev_err_probe(dev, PTR_ERR(uart), "UART-Takt fehlt\n");
	p->rate = clk_get_rate(uart);
	if (p->rate != 48000000)
		return dev_err_probe(dev, -EINVAL, "UART-Takt %lu statt 48000000\n", p->rate);

	eb_stop(p);
	ret = devm_request_irq(dev, irq, eb_irq, 0, "ttyebus", p);
	if (ret)
		return dev_err_probe(dev, ret, "IRQ nicht verfügbar\n");
	platform_set_drvdata(pdev, p);
	p->misc = (struct miscdevice) {
		.minor = MISC_DYNAMIC_MINOR,
		.name = "ttyebus",
		.fops = &eb_fops,
		.parent = dev,
		.mode = 0600,
	};
	return misc_register(&p->misc);
}

static void eb_remove(struct platform_device *pdev)
{
	struct eb_port *p = platform_get_drvdata(pdev);
	unsigned long flags;

	misc_deregister(&p->misc);
	spin_lock_irqsave(&p->lock, flags);
	p->dead = true;
	eb_stop(p);
	spin_unlock_irqrestore(&p->lock, flags);
	wake_up_interruptible_poll(&p->wait, EPOLLHUP | EPOLLERR);
}

static const struct of_device_id eb_ids[] = {
	{ .compatible = "ebus,ttyebus-zero-w" },
	{ }
};
MODULE_DEVICE_TABLE(of, eb_ids);

static struct platform_driver eb_driver = {
	.driver = {
		.name = "ttyebus",
		.of_match_table = eb_ids,
	},
	.probe = eb_probe,
	.remove = eb_remove,
};
module_platform_driver(eb_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("ttyebus PL011 für Raspberry Pi Zero W");
MODULE_VERSION("2.0-dev");
