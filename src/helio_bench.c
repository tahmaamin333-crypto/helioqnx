/*
 * helio_bench.c - latency measurement for HelioQNX
 *
 * Two numbers decide whether a monitor can be trusted on a real-time
 * system, and both are measured here rather than claimed:
 *
 *   msg   - full MsgSend/MsgReply round trip to the core, in microseconds.
 *           This is the cost of one sample crossing the microkernel.
 *   timer - the gap between when a periodic timer promised to fire and when
 *           the waiting thread actually ran, in microseconds.
 *
 * Both report min, mean, p50, p99 and max over the same run, because a mean
 * hides exactly the outlier that breaks a deadline.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>

#include "helio.h"

#define BENCH_DEFAULT_ITERS 20000
#define BENCH_TIMER_HZ 1000

static uint64_t g_cycles_per_sec;

static uint64_t now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;

    return (x < y) ? -1 : (x > y);
}

static void report(const char *label, uint64_t *samples, size_t n)
{
    uint64_t sum = 0;
    size_t i;

    if (n == 0)
        return;

    qsort(samples, n, sizeof(samples[0]), cmp_u64);
    for (i = 0; i < n; i++)
        sum += samples[i];

    printf("%-6s n=%-7zu min=%7.2f us  mean=%7.2f us  p50=%7.2f us  p99=%7.2f us  max=%7.2f us\n",
           label, n,
           (double)samples[0] / 1000.0,
           (double)sum / (double)n / 1000.0,
           (double)samples[n / 2] / 1000.0,
           (double)samples[(n * 99) / 100] / 1000.0,
           (double)samples[n - 1] / 1000.0);
}

static int bench_msg(int iters)
{
    uint64_t *samples;
    helio_ack_t ack;
    uint64_t payload = 0x1234567890ABCDEFULL;
    int coid, i, rc = 0;

    coid = name_open(HELIO_CORE_NAME, 0);
    if (coid == -1) {
        fprintf(stderr, "helio_bench: %s is not running: %s\n",
                HELIO_CORE_NAME, strerror(errno));
        return -1;
    }

    samples = calloc((size_t)iters, sizeof(*samples));
    if (samples == NULL) {
        ConnectDetach(coid);
        return -1;
    }

    for (i = 0; i < iters; i++) {
        uint64_t t0 = now_ns();

        if (MsgSend(coid, &payload, sizeof(payload), &ack, sizeof(ack)) == -1) {
            perror("helio_bench: MsgSend");
            rc = -1;
            break;
        }
        samples[i] = now_ns() - t0;
    }

    if (rc == 0)
        report("msg", samples, (size_t)iters);

    free(samples);
    ConnectDetach(coid);
    return rc;
}

static int bench_timer(int iters)
{
    struct sigevent event;
    struct itimerspec itime;
    struct sched_param sp;
    uint64_t *samples;
    uint64_t period_ns = 1000000000ULL / BENCH_TIMER_HZ;
    uint64_t expected;
    timer_t timer;
    int chid, coid, i;

    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 22;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    chid = ChannelCreate(0);
    coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid == -1 || coid == -1) {
        perror("helio_bench: channel setup");
        return -1;
    }

    samples = calloc((size_t)iters, sizeof(*samples));
    if (samples == NULL) {
        ConnectDetach(coid);
        ChannelDestroy(chid);
        return -1;
    }

    SIGEV_PULSE_INIT(&event, coid, SIGEV_PULSE_PRIO_INHERIT, HELIO_PULSE_TICK, 0);
    if (timer_create(CLOCK_MONOTONIC, &event, &timer) == -1) {
        perror("helio_bench: timer_create");
        free(samples);
        return -1;
    }
    itime.it_value.tv_sec = 0;
    itime.it_value.tv_nsec = (long)period_ns;
    itime.it_interval = itime.it_value;
    timer_settime(timer, 0, &itime, NULL);

    expected = now_ns() + period_ns;
    for (i = 0; i < iters; i++) {
        struct _pulse pulse;
        uint64_t t;

        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) == -1)
            break;
        t = now_ns();
        samples[i] = (t > expected) ? (t - expected) : (expected - t);
        expected += period_ns;
        if (expected + period_ns * 4 < t)
            expected = t + period_ns;
    }

    report("timer", samples, (size_t)i);

    timer_delete(timer);
    free(samples);
    ConnectDetach(coid);
    ChannelDestroy(chid);
    return 0;
}

int main(int argc, char *argv[])
{
    int iters = BENCH_DEFAULT_ITERS;
    int do_msg = 1, do_timer = 1;
    int i;

    g_cycles_per_sec = SYSPAGE_ENTRY(qtime)->cycles_per_sec;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            iters = atoi(argv[++i]);
        else if (strcmp(argv[i], "--msg-only") == 0)
            do_timer = 0;
        else if (strcmp(argv[i], "--timer-only") == 0)
            do_msg = 0;
        else if (strcmp(argv[i], "-h") == 0) {
            printf("usage: helio_bench [-n iters] [--msg-only|--timer-only]\n");
            return 0;
        }
    }

    printf("helio_bench: %d iterations, timer %d Hz, cpu %llu MHz\n",
           iters, BENCH_TIMER_HZ,
           (unsigned long long)(g_cycles_per_sec / 1000000ULL));

    if (do_msg && bench_msg(iters) != 0)
        return EXIT_FAILURE;
    if (do_timer && bench_timer(iters) != 0)
        return EXIT_FAILURE;

    return EXIT_SUCCESS;
}
