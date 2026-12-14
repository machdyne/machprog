/* The bus interfaces (bus/) must build as freestanding C99 for every
 * host: Linux, the CH32V003, Werkzeug (RP2040), Zeitlos. */
#include "mp_spi.h"
#include "mp_i2c.h"
#include "mp_dmi.h"
#include "mp_jtag.h"

int main(void)
{
	struct mp_spi s = { 0 };
	struct mp_i2c i = { 0 };
	struct mp_dmi d = { 0 };
	struct mp_jtag j = { 0 };
	return (s.xfer || i.xfer || d.ops || j.shift) ? 1 : 0;
}
