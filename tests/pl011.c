// SPDX-License-Identifier: GPL-3.0-or-later
/* Kleines Registermodell. Keine Geräte, kein Laden des Moduls. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <errno.h>

#define UART01x_DR 0
#define UART01x_ECR 4
#define UART01x_FR 0x18
#define UART011_IBRD 0x24
#define UART011_FBRD 0x28
#define UART011_LCRH 0x2c
#define UART011_CR 0x30
#define UART011_IMSC 0x38
#define UART011_MIS 0x40
#define UART011_ICR 0x44
#define UART011_DMACR 0x48
#define UART011_DR_OE 2048
#define UART011_DR_BE 1024
#define UART011_DR_PE 512
#define UART011_DR_FE 256
#define UART01x_FR_BUSY 8
#define UART01x_FR_RXFE 16
#define UART01x_FR_TXFF 32
#define UART011_OEIM 1024
#define UART011_BEIM 512
#define UART011_PEIM 256
#define UART011_FEIM 128
#define UART011_RXIM 16
#define UART01x_LCRH_WLEN_8 0x60
#define UART01x_CR_UARTEN 1
#define UART011_CR_RXE 512
#define UART011_CR_TXE 256

struct eb_port {
	unsigned int reg[80], rx, tx, count;
	bool fault, stuck;
};

static unsigned int eb_in(struct eb_port *p, unsigned int a)
{
	assert(a <= UART011_DMACR && a % 4 == 0);
	if (a == UART01x_DR && !p->stuck)
		p->reg[UART01x_FR] |= UART01x_FR_RXFE;
	return p->reg[a];
}

static void eb_out(struct eb_port *p, unsigned int a, unsigned int v)
{
	assert(a <= UART011_DMACR && a % 4 == 0);
	if (a == UART01x_DR)
		p->tx++;
	if (a == UART011_ICR)
		p->reg[UART011_MIS] &= ~v;
	p->reg[a] = v;
}

static bool eb_push(struct eb_port *p, unsigned char v)
{
	if (p->count == 512)
		return false;
	p->count++;
	p->rx = v;
	return true;
}

#include "../pl011.h"

int main(void)
{
	struct eb_port p = {0};

	assert(eb_start(&p, 0) == -EINVAL);
	p.reg[UART01x_FR] = UART01x_FR_BUSY;
	assert(eb_start(&p, 48000000) == -EBUSY);
	p.reg[UART01x_FR] = 0;
	p.stuck = true;
	assert(eb_start(&p, 48000000) == -EIO);
	assert(!p.reg[UART011_CR]);
	p.stuck = false;
	assert(!eb_start(&p, 48000000));
	assert(p.reg[UART011_IBRD] == 1250 && !p.reg[UART011_FBRD]);
	assert(p.reg[UART011_LCRH] == 0x60 && p.reg[UART011_CR] == 0x301);
	assert(p.reg[UART011_IMSC] == 0x790 && !p.tx);
	assert(!eb_receive(&p));
	for (unsigned int i = 0; i < 256; i++) {
		p.reg[UART01x_FR] = 0;
		assert(!eb_send(&p, i));
		assert(p.reg[UART01x_DR] == i);
		p.reg[UART011_MIS] = UART011_RXIM;
		assert(eb_receive(&p) && p.rx == i && !p.fault);
		assert(!eb_receive(&p));
	}
	p.reg[UART01x_FR] = UART01x_FR_TXFF;
	assert(eb_send(&p, 0) == -EAGAIN && p.tx == 256);
	for (int bit = 8; bit <= 11; bit++) {
		p.reg[UART01x_FR] = 0;
		p.reg[UART01x_DR] = (1u << bit) | 42;
		p.reg[UART011_MIS] = UART011_RXIM;
		assert(eb_receive(&p) && p.fault && p.count == 256);
		p.fault = false;
	}
	p.count = 512;
	p.reg[UART01x_FR] = 0;
	p.reg[UART01x_DR] = 42;
	p.reg[UART011_MIS] = UART011_RXIM;
	assert(eb_receive(&p) && p.fault && p.count == 512);
	eb_stop(&p);
	assert(!p.reg[UART011_CR] && !p.reg[UART011_IMSC]);
	puts("Registermodell OK: 2400 8N1, kein FIFO, 256 Bytes, Fehler und Stilllegung");
	return 0;
}
