// SPDX-License-Identifier: GPL-3.0-or-later
#define _DEFAULT_SOURCE
#include <termios.h>
#include <assert.h>
#include <stdio.h>
#include "../serial_mode.h"

int main(void)
{
	struct termios settings = {0};

	/* Entspricht SerialTransport::openInternal in ebusd 26.1. */
	assert(!cfsetspeed(&settings, B2400));
	settings.c_cflag |= CS8 | CLOCAL | CREAD;
	settings.c_iflag |= IGNPAR;
	settings.c_cc[VMIN] = 1;
	assert(eb_valid_mode(&settings));
	settings.c_cflag |= PARENB;
	assert(!eb_valid_mode(&settings));
	settings.c_cflag &= ~PARENB;
	settings.c_cc[VTIME] = 1;
	assert(!eb_valid_mode(&settings));
	settings.c_cc[VTIME] = 0;
	assert(!cfsetspeed(&settings, B9600));
	assert(!eb_valid_mode(&settings));
	puts("ARM32 termios OK: ebusd 26.1 direkt, unzulässige Modi abgelehnt");
	return 0;
}
