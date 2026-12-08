/*
 * helio.h - shared interfaces for HelioQNX
 *
 * HelioQNX is a real-time photovoltaic string monitor for QNX 8.0.
 * Everything that crosses a process boundary in this project is declared
 * here: the private message types used by the acquisition process to push
 * samples into the core, the devctl commands the core exposes on
 * /dev/helio/stats, and the pulse codes used for alert delivery.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#ifndef HELIO_H_
#define HELIO_H_

#include <stdint.h>
#include <devctl.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>

#define HELIO_VERSION_STRING "1.0.0"

/* slog2 message code used by every HelioQNX record; slog2info filters on it. */
#define HELIO_SLOG_CODE 0x4845u

/* Number of PV strings on the monitored array. */
#define HELIO_NSTRINGS 8

/* Names used with name_attach()/name_open() and resmgr_attach(). */
#define HELIO_CORE_NAME "helio_core"
#define HELIO_DEV_PATH "/dev/helio/stats"

/*
 * Private message types. Anything at or above _IO_MAX belongs to the
 * application; the range below it is reserved for the POSIX layer.
 */
#define HELIO_MSG_SAMPLE (_IO_MAX + 1)
#define HELIO_MSG_PING (_IO_MAX + 2)
#define HELIO_MSG_SUBSCRIBE (_IO_MAX + 3)

/* Pulse codes. TICK drives the periodic loops, ALERT is delivered to
 * clients that subscribed to alerts with ionotify(). */
#define HELIO_PULSE_TICK (_PULSE_CODE_MINAVAIL + 0)
#define HELIO_PULSE_ALERT (_PULSE_CODE_MINAVAIL + 1)

/* devctl() commands accepted on /dev/helio/stats. */
#define DCMD_HELIO_GET_SNAPSHOT __DIOTF(_DCMD_MISC, 1, helio_snapshot_t)
#define DCMD_HELIO_GET_INFO __DIOTF(_DCMD_MISC, 2, helio_info_t)
#define DCMD_HELIO_SET_THRESHOLD __DIOT(_DCMD_MISC, 3, helio_threshold_t)
#define DCMD_HELIO_RESET_BASELINE __DIOT(_DCMD_MISC, 4, uint32_t)
#define DCMD_HELIO_GET_COUNTERS __DIOTF(_DCMD_MISC, 5, helio_counters_t)
#define DCMD_HELIO_SUBSCRIBE __DIOT(_DCMD_MISC, 6, helio_subscribe_t)

/* One acquisition sample, as read from the inverter registers. */
typedef struct {
    uint32_t seq;          /* monotonic sample counter                */
    uint32_t rate_mhz;     /* acquisition rate in millihertz          */
    uint64_t ts_ns;        /* CLOCK_MONOTONIC timestamp at capture     */
    float bus_voltage_v;   /* DC bus voltage                          */
    float ambient_c;       /* enclosure temperature                   */
    float irradiance_wm2;  /* plane-of-array irradiance               */
    float string_current_a[HELIO_NSTRINGS];
    float string_voltage_v[HELIO_NSTRINGS];
} helio_sample_t;

/*
 * Wire format for a sample push: the message type first, then the sample.
 * The receiver must not rely on a union here - the type and the sample would
 * overlap and the type would read as the sample's first two bytes.
 */
typedef struct {
    uint16_t       type;
    helio_sample_t sample;
} helio_sample_msg_t;

/* Per-string state maintained by the core. */
typedef struct {
    uint32_t string_id;
    float power_w;       /* latest measured power                   */
    float baseline_w;    /* EWMA baseline of "healthy" power        */
    float drop_pct;      /* how far below baseline, in percent      */
    uint32_t alert;      /* 1 while the string is flagged           */
    uint32_t alert_count;/* number of alert episodes since start    */
} helio_string_state_t;

/* Full snapshot handed to clients through devctl. */
typedef struct {
    uint32_t magic;      /* HELIO_SNAPSHOT_MAGIC                    */
    uint32_t seq;        /* last sample sequence number             */
    uint64_t ts_ns;      /* timestamp of that sample                */
    float total_power_w;
    float baseline_total_w;
    float irradiance_wm2;
    float ambient_c;
    float bus_voltage_v;
    uint32_t active_alerts;
    uint32_t uptime_s;
    helio_string_state_t strings[HELIO_NSTRINGS];
} helio_snapshot_t;

#define HELIO_SNAPSHOT_MAGIC 0x48454C31u /* "HEL1" */

typedef struct {
    char version[16];
    char build[32];
    uint32_t sample_rate_mhz;
    uint32_t strings;
    uint32_t drop_threshold_pct;
    uint32_t drop_samples;
} helio_info_t;

typedef struct {
    uint32_t drop_threshold_pct; /* alert when power falls this far below baseline */
    uint32_t drop_samples;       /* ...for this many consecutive samples           */
} helio_threshold_t;

typedef struct {
    uint64_t samples_in;
    uint64_t samples_dropped;
    uint64_t alerts_raised;
    uint64_t tick_count;
    uint64_t tick_jitter_min_ns;
    uint64_t tick_jitter_avg_ns;
    uint64_t tick_jitter_max_ns;
    uint64_t msg_rx_count;
} helio_counters_t;

/*
 * Alert subscription: a dashboard hands the core its own channel connection
 * and gets a HELIO_PULSE_ALERT pulse the moment a string falls below
 * threshold, so it never has to poll for alert state.
 */
typedef struct {
    int32_t coid;      /* client's ConnectAttach() id for its own channel */
    int32_t priority;  /* pulse priority, or SIGEV_PULSE_PRIO_INHERIT */
} helio_subscribe_t;

/* Reply the core sends back to the acquisition process. */
typedef struct {
    uint32_t accepted;
    uint32_t active_alerts;
} helio_ack_t;

#endif /* HELIO_H_ */
