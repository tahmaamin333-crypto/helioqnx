/*
 * helio_sim.h - deterministic PV array model used by helio_acq
 *
 * The acquisition process has two sources: a simulated inverter (default,
 * so the project runs on any target including QEMU with no hardware) and a
 * Modbus TCP inverter, selected at runtime. This header declares the
 * simulated source only.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#ifndef HELIO_SIM_H_
#define HELIO_SIM_H_

#include <stdint.h>
#include "helio.h"

typedef struct {
    uint64_t rng_state;
    uint64_t start_ns;
    float cloud;          /* 0 = clear sky, 1 = fully overcast */
    float soiling[HELIO_NSTRINGS];
    float shade[HELIO_NSTRINGS];
    uint32_t fault_string; /* string with an injected partial outage, or ~0 */
    uint64_t fault_until_ns;
} helio_sim_t;

void helio_sim_init(helio_sim_t *sim, uint64_t seed);
void helio_sim_sample(helio_sim_t *sim, uint64_t now_ns, helio_sample_t *out);

#endif /* HELIO_SIM_H_ */
