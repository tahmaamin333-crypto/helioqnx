/*
 * helio_probe.c - one-shot client that exercises every interface the core
 * publishes on /dev/helio/stats: the devctl() control path and the JSON
 * read() path. Useful on a target where no dashboard is running.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "helio.h"

int main(void)
{
    helio_info_t info;
    helio_snapshot_t snap;
    helio_counters_t counters;
    char buf[2048];
    int fd, rc, n;

    fd = open(HELIO_DEV_PATH, O_RDWR);
    if (fd == -1) {
        printf("helio_probe: cannot open %s: %s\n", HELIO_DEV_PATH, strerror(errno));
        return 1;
    }

    memset(&info, 0, sizeof(info));
    rc = devctl(fd, DCMD_HELIO_GET_INFO, &info, sizeof(info), NULL);
    printf("helio_probe: GET_INFO rc=%d version=%s strings=%u\n",
           rc, info.version, info.strings);

    memset(&snap, 0, sizeof(snap));
    rc = devctl(fd, DCMD_HELIO_GET_SNAPSHOT, &snap, sizeof(snap), NULL);
    printf("helio_probe: GET_SNAPSHOT rc=%d magic=%08x seq=%u total_w=%.1f alerts=%u\n",
           rc, snap.magic, snap.seq, (double)snap.total_power_w, snap.active_alerts);

    rc = devctl(fd, DCMD_HELIO_GET_COUNTERS, &counters, sizeof(counters), NULL);
    printf("helio_probe: GET_COUNTERS rc=%d samples_in=%llu ticks=%llu\n",
           rc, (unsigned long long)counters.samples_in,
           (unsigned long long)counters.tick_count);

    n = read(fd, buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        printf("helio_probe: read %d bytes: %.100s\n", n, buf);
    } else {
        printf("helio_probe: read failed: %s\n", strerror(errno));
    }

    close(fd);
    return 0;
}
