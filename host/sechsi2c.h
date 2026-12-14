/*
 * sechsi2c: bus/mp_i2c.h over a programmer's I2C commands.
 */

#ifndef SECHSI2C_H
#define SECHSI2C_H

#include "mp_i2c.h"
#include "mpclient.h"

/* khz: the bus clock (INFO), for timeouts */
void sechsi2c_init(struct mp_i2c *b, struct mp_client *cl, unsigned khz);

#endif
