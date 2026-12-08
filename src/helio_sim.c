/*
 * helio_sim.c - deterministic photovoltaic array model
 *
 * Produces the same register values a Modbus inverter would: per-string
 * current and voltage plus bus voltage, irradiance and enclosure
 * temperature. The model includes a slow diurnal curve, moving cloud
 * transients, per-string soiling, one shaded string, and an injectable
 * partial outage used to exercise the alert path during the demo.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#include <math.h>
#include <string.h>

#include "helio_sim.h"

#define SIM_TWO_PI 6.28318530718f

static float sim_rand(helio_sim_t *sim)
{
    /* xorshift64* : deterministic, no libc rand() state shared with anything */
    uint64_t x = sim->rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    sim->rng_state = x;
    return (float)((x * 2685821657736338717ULL) >> 40) / 16777216.0f;
}

void helio_sim_init(helio_sim_t *sim, uint64_t seed)
{
    int i;

    memset(sim, 0, sizeof(*sim));
    sim->rng_state = seed ? seed : 0x9E3779B97F4A7C15ULL;
    sim->start_ns = 0;
    sim->cloud = 0.15f;
    sim->fault_string = ~0u;
    sim->fault_until_ns = 0;

    for (i = 0; i < HELIO_NSTRINGS; i++) {
        sim->soiling[i] = 0.97f - 0.004f * (float)i;
        sim->shade[i] = 1.0f;
    }
    /* One string sits under a vent pipe: a permanent, mild shade. */
    sim->shade[5] = 0.92f;
}

void helio_sim_sample(helio_sim_t *sim, uint64_t now_ns, helio_sample_t *out)
{
    float t, diurnal, cloud, irradiance, ambient;
    int i;

    if (sim->start_ns == 0)
        sim->start_ns = now_ns;

    t = (float)(now_ns - sim->start_ns) / 1e9f;

    /*
     * A compressed "solar day": the full irradiance curve runs over 120 s so
     * a demo shows morning, noon and evening without waiting for the sun.
     */
    diurnal = sinf(SIM_TWO_PI * (t / 120.0f));
    if (diurnal < 0.0f)
        diurnal = 0.0f;

    /*
     * Clouds: a slow random walk. Kept gentle (a few percent of irradiance)
     * so a passing cloud dims the whole array together without tripping the
     * per-string alert, which is what a real array does: an EWMA baseline
     * absorbs weather, and only a string that falls away from its neighbours
     * is a fault.
     */
    sim->cloud += (sim_rand(sim) - 0.5f) * 0.008f;
    if (sim->cloud < 0.0f)
        sim->cloud = 0.0f;
    if (sim->cloud > 0.30f)
        sim->cloud = 0.30f;
    cloud = 1.0f - sim->cloud * 0.30f;

    irradiance = 1000.0f * diurnal * cloud;
    ambient = 22.0f + 14.0f * diurnal - 6.0f * sim->cloud;

    if (sim->fault_string != ~0u && now_ns > sim->fault_until_ns)
        sim->fault_string = ~0u;

    out->bus_voltage_v = 0.0f;
    for (i = 0; i < HELIO_NSTRINGS; i++) {
        float cell_t = ambient + irradiance * 0.025f;
        float vmpp = 41.5f * (1.0f - 0.0032f * (cell_t - 25.0f));
        float impp = 10.4f * (irradiance / 1000.0f) * sim->soiling[i] * sim->shade[i];
        float noise = 1.0f + (sim_rand(sim) - 0.5f) * 0.012f;

        if (sim->fault_string == (uint32_t)i) {
            /* A string dropping offline: current collapses, voltage stays. */
            impp *= 0.35f;
        }

        out->string_current_a[i] = impp * noise;
        out->string_voltage_v[i] = vmpp * (1.0f + (sim_rand(sim) - 0.5f) * 0.004f);
        out->bus_voltage_v += out->string_voltage_v[i];
    }
    out->bus_voltage_v /= (float)HELIO_NSTRINGS;
    out->irradiance_wm2 = irradiance;
    out->ambient_c = ambient;
}
