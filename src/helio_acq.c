/*
 * helio_acq.c - data acquisition process for HelioQNX
 *
 * Runs a SCHED_FIFO thread driven by a POSIX timer whose expiry is delivered
 * as a pulse (SIGEV_PULSE), reads one sample from the configured inverter
 * source, and pushes it to helio_core with a single MsgSend(). It also
 * measures its own wake-up jitter against CLOCK_MONOTONIC, which is the
 * number that matters on a real-time OS: not how fast a sample is read, but
 * how far the read ever strays from its schedule.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/slog2.h>
#include <sys/syspage.h>

#include "helio.h"
#include "helio_sim.h"

/* delay() comes from QNX's <unistd.h>; declared here so the file also
 * parses against a host libc during development. */
/* delay() comes from <unistd.h> on QNX: unsigned delay(unsigned int) */

#define HELIO_ACQ_PRIORITY 21
#define HELIO_ACQ_DEFAULT_HZ 20
#define HELIO_ACQ_LOG_EVERY 100

static volatile sig_atomic_t g_stop;
static slog2_buffer_t g_logbuf;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static uint64_t now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void log_open(void)
{
    slog2_buffer_set_config_t config;
    slog2_buffer_t buffer;

    memset(&config, 0, sizeof(config));
    config.buffer_set_name = "helio";
    config.num_buffers = 1;
    config.verbosity_level = SLOG2_INFO;
    config.buffer_config[0].buffer_name = "acq";
    config.buffer_config[0].num_pages = 4;

    if (slog2_register(&config, &buffer, 0) == 0)
        g_logbuf = buffer;
}

static int connect_core(int timeout_s)
{
    int coid;
    int waited = 0;

    for (;;) {
        coid = name_open(HELIO_CORE_NAME, 0);
        if (coid != -1)
            return coid;
        if (g_stop || waited >= timeout_s * 100)
            return -1;
        delay(10); /* 10 ms; core may still be starting */
        waited++;
    }
}

int main(int argc, char *argv[])
{
    helio_sim_t sim;
    helio_sample_t sample;
    helio_sample_msg_t out;
    helio_ack_t ack;
    struct sigevent event;
    struct itimerspec itime;
    struct sched_param sp;
    struct sigaction sa;
    timer_t timer;
    int chid, coid_pulse, coid_core;
    int rate_hz = HELIO_ACQ_DEFAULT_HZ;
    int i;
    uint64_t period_ns, expected_ns, worst_ns = 0, sum_ns = 0, count = 0;
    uint32_t seq = 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0 && i + 1 < argc)
            rate_hz = atoi(argv[++i]);
        else if (strcmp(argv[i], "-h") == 0) {
            printf("usage: helio_acq [-r rate_hz]\n");
            return 0;
        }
    }
    if (rate_hz < 1 || rate_hz > 1000) {
        fprintf(stderr, "helio_acq: rate must be 1..1000 Hz\n");
        return EXIT_FAILURE;
    }
    period_ns = 1000000000ULL / (uint64_t)rate_hz;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    log_open();

    /* Real-time priority: acquisition must never wait behind the dashboard. */
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = HELIO_ACQ_PRIORITY;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) {
        fprintf(stderr, "helio_acq: cannot set SCHED_FIFO priority %d: %s\n",
                HELIO_ACQ_PRIORITY, strerror(errno));
        return EXIT_FAILURE;
    }

    chid = ChannelCreate(0);
    if (chid == -1) {
        perror("helio_acq: ChannelCreate");
        return EXIT_FAILURE;
    }
    coid_pulse = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid_pulse == -1) {
        perror("helio_acq: ConnectAttach");
        return EXIT_FAILURE;
    }

    coid_core = connect_core(10);
    if (coid_core == -1) {
        fprintf(stderr, "helio_acq: %s is not running\n", HELIO_CORE_NAME);
        return EXIT_FAILURE;
    }

    helio_sim_init(&sim, 0xC0FFEEULL);

    SIGEV_PULSE_INIT(&event, coid_pulse, SIGEV_PULSE_PRIO_INHERIT, HELIO_PULSE_TICK, 0);
    if (timer_create(CLOCK_MONOTONIC, &event, &timer) == -1) {
        perror("helio_acq: timer_create");
        return EXIT_FAILURE;
    }
    /* tv_nsec must stay below one second, so split slow rates into seconds. */
    itime.it_value.tv_sec = (time_t)(period_ns / 1000000000ULL);
    itime.it_value.tv_nsec = (long)(period_ns % 1000000000ULL);
    itime.it_interval = itime.it_value;
    if (timer_settime(timer, 0, &itime, NULL) == -1) {
        perror("helio_acq: timer_settime");
        return EXIT_FAILURE;
    }

    printf("helio_acq: %d Hz, SCHED_FIFO %d, pushing to %s\n",
           rate_hz, HELIO_ACQ_PRIORITY, HELIO_CORE_NAME);
    if (g_logbuf)
        slog2f(g_logbuf, HELIO_SLOG_CODE, SLOG2_INFO, "acquisition started at %d Hz", rate_hz);

    expected_ns = now_ns() + period_ns;

    while (!g_stop) {
        struct _pulse pulse;
        uint64_t t;

        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) == -1) {
            if (errno == EINTR)
                continue;
            break;
        }

        t = now_ns();

        /* Jitter: how far this wake-up landed from where the timer promised. */
        {
            uint64_t late = (t > expected_ns) ? (t - expected_ns) : (expected_ns - t);

            sum_ns += late;
            count++;
            if (late > worst_ns)
                worst_ns = late;
        }
        expected_ns += period_ns;
        if (expected_ns + period_ns * 4 < t) /* we fell far behind: resync */
            expected_ns = t + period_ns;

        memset(&sample, 0, sizeof(sample));
        sample.seq = seq++;
        sample.rate_mhz = (uint32_t)rate_hz * 1000u;
        sample.ts_ns = t;
        helio_sim_sample(&sim, t, &sample);

        /*
         * One message, one reply. If the core is busy the send blocks, which
         * is the behaviour we want: no queue growth, no lost samples, and the
         * back-pressure is visible in the jitter numbers above.
         */
        out.type = HELIO_MSG_SAMPLE;
        out.sample = sample;
        if (MsgSend(coid_core, &out, sizeof(out), &ack, sizeof(ack)) == -1) {
            if (errno == ESRCH) {
                fprintf(stderr, "helio_acq: core went away, reconnecting\n");
                ConnectDetach(coid_core);
                coid_core = connect_core(10);
                if (coid_core == -1)
                    break;
                continue;
            }
            perror("helio_acq: MsgSend");
            break;
        }

        if (count % HELIO_ACQ_LOG_EVERY == 0) {
            unsigned long avg_us = (unsigned long)(sum_ns / count) / 1000UL;
            unsigned long max_us = (unsigned long)worst_ns / 1000UL;

            if (g_logbuf)
                slog2f(g_logbuf, HELIO_SLOG_CODE, SLOG2_INFO,
                       "samples=%llu jitter avg=%luus max=%luus alerts=%u",
                       (unsigned long long)count, avg_us, max_us, ack.active_alerts);
        }

        if (seq % (uint32_t)(rate_hz * 30) == 0) {
            /* Every 30 s: inject a 12 s partial outage on one string, once. */
            if (sim.fault_string == ~0u && seq != 0) {
                sim.fault_string = 3;
                sim.fault_until_ns = t + 12000000000ULL;
                printf("helio_acq: injecting string 3 outage for 12 s\n");
                if (g_logbuf)
                    slog2f(g_logbuf, HELIO_SLOG_CODE, SLOG2_WARNING, "injected outage on string 3");
            }
        }
    }

    timer_delete(timer);
    printf("helio_acq: stopped after %llu samples, worst jitter %llu us\n",
           (unsigned long long)count, (unsigned long long)(worst_ns / 1000ULL));
    if (g_logbuf)
        slog2f(g_logbuf, HELIO_SLOG_CODE, SLOG2_INFO, "acquisition stopped");

    ConnectDetach(coid_core);
    ConnectDetach(coid_pulse);
    ChannelDestroy(chid);
    return EXIT_SUCCESS;
}
