#ifndef POWERBAR_SAMPLE_H
#define POWERBAR_SAMPLE_H

#include <stdbool.h>

#include "reading.h"

// Takes a reading. With allow_smc, live SMC power values replace the driver's
// once-a-minute telemetry. Returns false if there is nothing to report.
bool sample(Reading *r, bool allow_smc);

#endif
