/*
 * helio_dash.c - text dashboard for HelioQNX
 *
 * A pure client: it opens /dev/helio/stats, reads snapshots with devctl(),
 * hands the core its channel with DCMD_HELIO_SUBSCRIBE, and blocks in
 * MsgReceivePulse() for the alert pulses the core sends. Nothing here polls
 * the core for alert state, and nothing here needs to run with any privilege
 * beyond opening the device.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/neutrino.h>

#include "helio.h"

#define HELIO_DASH_REFRESH_MS 500
#define HELIO_PULSE_REFRESH  (_PULSE_CODE_MINAVAIL + 2)
#define HELIO_BAR_WIDTH 28

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

/* Fills out[] with `filled` full blocks and returns the count. */
static int draw_bar(char *out, size_t len, float fraction)
{
    int filled, i;
    const char *full = "\xe2\x96\x88";   /* U+2588 full block */

    if (fraction < 0.0f)
        fraction = 0.0f;
    if (fraction > 1.0f)
        fraction = 1.0f;
    filled = (int)(fraction * HELIO_BAR_WIDTH + 0.5f);

    out[0] = '\0';
    for (i = 0; i < filled && strlen(out) + 4 < len; i++)
        strcat(out, full);
    return filled;
}

static void render(const helio_snapshot_t *snap)
{
    char bar[HELIO_BAR_WIDTH * 4 + 8];
    char tail[HELIO_BAR_WIDTH * 4 + 8];
    const char *light = "\xe2\x96\x91";  /* U+2591 light shade */
    int i, k, filled;
    float peak = 1.0f;

    for (i = 0; i < HELIO_NSTRINGS; i++) {
        if (snap->strings[i].baseline_w > peak)
            peak = snap->strings[i].baseline_w;
    }

    printf("\x1b[H\x1b[2J");
    printf("HelioQNX  |  QNX 8.0  |  uptime %us  |  sample #%u\n",
           snap->uptime_s, snap->seq);
    if (snap->active_alerts > 0)
        printf("\x1b[41m\x1b[97m *** ALERT: %u string(s) below threshold *** \x1b[0m\n",
               snap->active_alerts);
    else
        printf("\x1b[42m\x1b[97m  array nominal - all strings tracking baseline  \x1b[0m\n");
    printf("irradiance %4.0f W/m2   ambient %4.1f C   bus %5.1f V   alerts %u\n\n",
           (double)snap->irradiance_wm2, (double)snap->ambient_c,
           (double)snap->bus_voltage_v, snap->active_alerts);

    for (i = 0; i < HELIO_NSTRINGS; i++) {
        const helio_string_state_t *st = &snap->strings[i];

        filled = draw_bar(bar, sizeof(bar), st->power_w / (peak * 1.1f));
        tail[0] = '\0';
        for (k = filled; k < HELIO_BAR_WIDTH; k++)
            strcat(tail, light);
        printf("  S%d  \x1b[32m%s\x1b[90m%s\x1b[0m %6.1f W  base %6.1f W  drop %5.1f%%  %s\n",
               i, bar, tail, (double)st->power_w, (double)st->baseline_w,
               (double)st->drop_pct,
               st->alert ? "\x1b[31mALERT\x1b[0m" : "ok");
    }

    printf("\n  array %6.1f W   baseline %6.1f W\n",
           (double)snap->total_power_w, (double)snap->baseline_total_w);
    printf("\n  waiting for alert pulses from the core  |  Ctrl-C to quit\n");
    fflush(stdout);
}

int main(int argc, char *argv[])
{
    helio_snapshot_t snap;
    helio_info_t info;
    helio_subscribe_t sub;
    struct sigaction sa;
    timer_t refresh_timer;
    struct sigevent refresh_event;
    struct itimerspec refresh_interval;
    int fd, chid, coid;
    int rc;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0) {
            printf("usage: helio_dash\n");
            return 0;
        }
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    fd = open(HELIO_DEV_PATH, O_RDWR);
    if (fd == -1) {
        fprintf(stderr, "helio_dash: cannot open %s: %s\n",
                HELIO_DEV_PATH, strerror(errno));
        return EXIT_FAILURE;
    }

    memset(&info, 0, sizeof(info));
    rc = devctl(fd, DCMD_HELIO_GET_INFO, &info, sizeof(info), NULL);
    if (rc != EOK)
        fprintf(stderr, "helio_dash: DCMD_HELIO_GET_INFO failed: %s (%d)\n",
                strerror(rc), rc);

    chid = ChannelCreate(0);
    if (chid == -1) {
        perror("helio_dash: ChannelCreate");
        return EXIT_FAILURE;
    }
    coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        perror("helio_dash: ConnectAttach");
        return EXIT_FAILURE;
    }

    memset(&sub, 0, sizeof(sub));
    sub.coid = coid;
    sub.priority = SIGEV_PULSE_PRIO_INHERIT;
    rc = devctl(fd, DCMD_HELIO_SUBSCRIBE, &sub, sizeof(sub), NULL);
    if (rc != EOK)
        fprintf(stderr, "helio_dash: DCMD_HELIO_SUBSCRIBE failed: %s (%d)\n",
                strerror(rc), rc);

    printf("helio_dash: core %s build %s, %u strings, alert at %u%% over %u samples\n",
           info.version, info.build, info.strings,
           info.drop_threshold_pct, info.drop_samples);

    /*
     * A periodic local timer pulses the same channel, so the dashboard
     * redraws every HELIO_DASH_REFRESH_MS whether or not an alert fires.
     */
    SIGEV_PULSE_INIT(&refresh_event, coid, SIGEV_PULSE_PRIO_INHERIT,
                     HELIO_PULSE_REFRESH, 0);
    if (timer_create(CLOCK_MONOTONIC, &refresh_event, &refresh_timer) == -1) {
        perror("helio_dash: timer_create");
        return EXIT_FAILURE;
    }
    refresh_interval.it_value.tv_sec = 0;
    refresh_interval.it_value.tv_nsec = HELIO_DASH_REFRESH_MS * 1000000L;
    refresh_interval.it_interval = refresh_interval.it_value;
    if (timer_settime(refresh_timer, 0, &refresh_interval, NULL) == -1) {
        perror("helio_dash: timer_settime");
        return EXIT_FAILURE;
    }

    while (!g_stop) {
        struct _pulse pulse;
        int rc2;

        memset(&snap, 0, sizeof(snap));
        rc2 = devctl(fd, DCMD_HELIO_GET_SNAPSHOT, &snap, sizeof(snap), NULL);
        if (rc2 != EOK) {
            fprintf(stderr, "helio_dash: DCMD_HELIO_GET_SNAPSHOT failed: %s (%d)\n",
                    strerror(rc2), rc2);
            break;
        }
        render(&snap);

        rc2 = MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL);

        if (rc2 == 0 && pulse.code == HELIO_PULSE_ALERT) {
            printf("\x1b[31m*** ALERT: %d string(s) fell below threshold ***\x1b[0m\n",
                   pulse.value.sival_int);
            fflush(stdout);
        } else if (rc2 == -1 && errno != ETIMEDOUT && errno != EINTR) {
            perror("helio_dash: MsgReceivePulse");
            break;
        }
    }

    timer_delete(refresh_timer);
    ConnectDetach(coid);
    ChannelDestroy(chid);
    close(fd);
    printf("\nhelio_dash: detached\n");
    return EXIT_SUCCESS;
}
