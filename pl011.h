/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Registerzugriffe unter dem Gerätespinlock. Auch im MMIO-Modell getestet. */
#ifndef TTYEBUS_PL011_H
#define TTYEBUS_PL011_H

#define EB_ERRORS (UART011_DR_OE | UART011_DR_BE | UART011_DR_PE | UART011_DR_FE)
#define EB_MASK (UART011_RXIM | UART011_OEIM | UART011_BEIM | UART011_PEIM | UART011_FEIM)

static inline int eb_divisor(unsigned long rate, unsigned int *divider)
{
	/* Teiler in 1/64-Schritten, 16-fache Abtastung bei 2400 Baud. */
	if (rate < 38400 || rate > 250000000)
		return -EINVAL;
	*divider = (rate + 300) / 600;
	return 0;
}

static inline void eb_stop(struct eb_port *p)
{
	eb_out(p, UART011_IMSC, 0);
	eb_out(p, UART011_CR, 0);
	eb_out(p, UART011_ICR, 0x7ff);
	eb_in(p, UART01x_FR);
}

static inline int eb_start(struct eb_port *p, unsigned long rate)
{
	unsigned int div;
	int i;

	if (eb_divisor(rate, &div))
		return -EINVAL;
	if (eb_in(p, UART01x_FR) & UART01x_FR_BUSY)
		return -EBUSY;

	eb_stop(p);
	eb_out(p, UART011_DMACR, 0);
	eb_out(p, UART011_IBRD, div >> 6);
	eb_out(p, UART011_FBRD, div & 63);
	/* LCRH übernimmt die Teiler. FEN bleibt aus. */
	eb_out(p, UART011_LCRH, UART01x_LCRH_WLEN_8);
	for (i = 0; i < 32 && !(eb_in(p, UART01x_FR) & UART01x_FR_RXFE); i++)
		eb_in(p, UART01x_DR);
	if (!(eb_in(p, UART01x_FR) & UART01x_FR_RXFE))
		return -EIO;
	eb_out(p, UART01x_ECR, 0);
	eb_out(p, UART011_ICR, 0x7ff);
	eb_out(p, UART011_IMSC, EB_MASK);
	eb_out(p, UART011_CR, UART01x_CR_UARTEN | UART011_CR_RXE | UART011_CR_TXE);
	return 0;
}

static inline int eb_send(struct eb_port *p, unsigned char byte)
{
	if (eb_in(p, UART01x_FR) & UART01x_FR_TXFF)
		return -EAGAIN;
	eb_out(p, UART01x_DR, byte);
	return 0;
}

static inline bool eb_receive(struct eb_port *p)
{
	unsigned int status = eb_in(p, UART011_MIS) & EB_MASK;
	unsigned int data;

	if (!status)
		return false;

	eb_out(p, UART011_ICR, status);
	if (status & ~UART011_RXIM)
		p->fault = true;
	if (!(eb_in(p, UART01x_FR) & UART01x_FR_RXFE)) {
		data = eb_in(p, UART01x_DR);
		if ((data & EB_ERRORS) || !eb_push(p, data & 255))
			p->fault = true;
	}
	if (p->fault)
		eb_out(p, UART01x_ECR, 0);
	return true;
}
#endif
