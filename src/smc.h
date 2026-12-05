// Read-only access to the System Management Controller (no root needed).
#ifndef POWERBAR_SMC_H
#define POWERBAR_SMC_H

#include <stdbool.h>

bool smc_open(void);
void smc_close(void);
// Reads a numeric key (types flt, si8/16/32, ui8/16/32). Returns false if missing.
bool smc_read(const char key[4], double *out);

#endif
