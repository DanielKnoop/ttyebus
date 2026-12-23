/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TTYEBUS_SERIAL_MODE_H
#define TTYEBUS_SERIAL_MODE_H

/* Gemeinsame Prüfung für Kernel und ARM-Benutzerprogramm. */
static inline int eb_valid_mode(const struct termios *t)
{
	return (t->c_cflag & (CBAUD | CSIZE | PARENB | CSTOPB | CRTSCTS | CREAD))
		== (B2400 | CS8 | CREAD) && !t->c_lflag && !t->c_oflag &&
		!(t->c_iflag & ~IGNPAR) && t->c_cc[VMIN] == 1 && !t->c_cc[VTIME];
}
#endif
