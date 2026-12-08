/*
 * helio_core.c - the HelioQNX core: a QNX resource manager
 *
 * The core owns everything that has to be consistent: the latest sample,
 * the per-string baseline, the alert state and the counters. It presents
 * that state two ways, both native to QNX:
 *
 *   1. A resource manager on /dev/helio/stats, so any process (including
 *      shell tools and a future graphical dashboard) can open() it, read()
 *      it as JSON, or drive it with devctl().
 *   2. A name-attached channel, helio_core, that helio_acq sends samples to
 *      with a single MsgSend() and helio_bench measures round-trip latency on.
 *
 * Alerts reach clients as pulses through ionotify(): a dashboard blocks in
 * MsgReceivePulse() and is woken by the microkernel the moment a string
 * drops, without polling. A 1 Hz timer pulse drives the housekeeping tick.
 *
 * Copyright (c) 2026 Amin Sayed. MIT licensed, see LICENSE.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/slog2.h>
#include <sys/syspage.h>

#include "helio.h"

#define HELIO_CORE_PRIORITY 18
#define HELIO_TICK_MS 1000
#define HELIO_BASELINE_ALPHA 0.05f

typedef struct {
    pthread_mutex_t lock;

    helio_sample_t last;
    int have_sample;

    helio_string_state_t strings[HELIO_NSTRINGS];
    uint32_t consecutive_low[HELIO_NSTRINGS];

    uint32_t drop_threshold_pct;
    uint32_t drop_samples;

    helio_counters_t counters;
    uint64_t start_ns;
    uint64_t last_tick_ns;

    /* Alert subscriber: the client channel that gets a pulse on an alert. */
    int sub_coid;
    int sub_priority;
    int sub_valid;

    slog2_buffer_t logbuf;
} helio_state_t;

static helio_state_t g_state;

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
    config.buffer_config[0].buffer_name = "core";
    config.buffer_config[0].num_pages = 4;

    if (slog2_register(&config, &buffer, 0) == 0)
        g_state.logbuf = buffer;
}

/* ------------------------------------------------------------------ */
/* state updates                                                       */
/* ------------------------------------------------------------------ */

static void deliver_alert_locked(uint32_t alerts)
{
    if (!g_state.sub_valid)
        return;

    if (MsgSendPulse(g_state.sub_coid, g_state.sub_priority,
                     HELIO_PULSE_ALERT, (int)alerts) == -1) {
        if (g_state.logbuf)
            slog2f(g_state.logbuf, HELIO_SLOG_CODE, SLOG2_WARNING,
                   "MsgSendPulse failed: %s", strerror(errno));
        g_state.sub_valid = 0;
    }
}

static void apply_sample(helio_sample_t *sample)
{
    int i;
    uint32_t alerts = 0;

    pthread_mutex_lock(&g_state.lock);

    g_state.last = *sample;
    g_state.have_sample = 1;
    g_state.counters.samples_in++;

    for (i = 0; i < HELIO_NSTRINGS; i++) {
        helio_string_state_t *st = &g_state.strings[i];
        float power = sample->string_current_a[i] * sample->string_voltage_v[i];

        st->string_id = (uint32_t)i;
        st->power_w = power;

        if (st->baseline_w <= 0.0f)
            st->baseline_w = power;

        /*
         * EWMA baseline. It tracks the array over minutes, so a cloud that
         * dims every string equally does not raise an alert, but one string
         * falling away from the others does.
         */
        if (st->alert == 0)
            st->baseline_w += (power - st->baseline_w) * HELIO_BASELINE_ALPHA;

        if (st->baseline_w > 1.0f) {
            st->drop_pct = 100.0f * (st->baseline_w - power) / st->baseline_w;
            if (st->drop_pct < 0.0f)
                st->drop_pct = 0.0f;
        } else {
            st->drop_pct = 0.0f;
        }

        if (st->drop_pct >= (float)g_state.drop_threshold_pct) {
            g_state.consecutive_low[i]++;
            if (g_state.consecutive_low[i] >= g_state.drop_samples) {
                if (st->alert == 0) {
                    st->alert = 1;
                    st->alert_count++;
                    g_state.counters.alerts_raised++;
                    if (g_state.logbuf)
                        slog2f(g_state.logbuf, HELIO_SLOG_CODE, SLOG2_WARNING,
                               "string %d alert: %.1f%% below baseline (%.0f W)",
                               i, (double)st->drop_pct, (double)power);
                }
            }
        } else if (st->drop_pct < (float)g_state.drop_threshold_pct / 2.0f) {
            g_state.consecutive_low[i] = 0;
            st->alert = 0;
        }

        alerts += st->alert;
    }

    if (alerts > 0)
        deliver_alert_locked(alerts);

    pthread_mutex_unlock(&g_state.lock);
}

static void fill_snapshot(helio_snapshot_t *snap)
{
    int i;
    float total = 0.0f, baseline = 0.0f;

    pthread_mutex_lock(&g_state.lock);

    memset(snap, 0, sizeof(*snap));
    snap->magic = HELIO_SNAPSHOT_MAGIC;
    snap->seq = g_state.last.seq;
    snap->ts_ns = g_state.last.ts_ns;
    snap->irradiance_wm2 = g_state.last.irradiance_wm2;
    snap->ambient_c = g_state.last.ambient_c;
    snap->bus_voltage_v = g_state.last.bus_voltage_v;
    snap->uptime_s = (uint32_t)((now_ns() - g_state.start_ns) / 1000000000ULL);

    for (i = 0; i < HELIO_NSTRINGS; i++) {
        snap->strings[i] = g_state.strings[i];
        total += g_state.strings[i].power_w;
        baseline += g_state.strings[i].baseline_w;
        snap->active_alerts += g_state.strings[i].alert;
    }
    snap->total_power_w = total;
    snap->baseline_total_w = baseline;

    pthread_mutex_unlock(&g_state.lock);
}

/* ------------------------------------------------------------------ */
/* resource manager handlers                                           */
/* ------------------------------------------------------------------ */

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status;
    int dcmd;
    size_t req;
    void *data;
    size_t nbytes = 0;

    if ((status = iofunc_devctl_default(ctp, msg, (iofunc_ocb_t *)ocb)) != (int)_RESMGR_DEFAULT)
        return status;

    /*
     * Read the request fields first. io_devctl_t is a union, so msg->i and
     * msg->o share storage: clearing the reply header before reading them
     * would wipe the dcmd and the client's buffer size.
     */
    dcmd = msg->i.dcmd;
    req = (size_t)msg->i.nbytes;
    memset(&msg->o, 0, sizeof(msg->o));
    /* The reply data lives in the output header's data area, not the input's. */
    data = _DEVCTL_DATA(msg->o);

    switch (dcmd) {
    case DCMD_HELIO_GET_SNAPSHOT:
        if (req < sizeof(helio_snapshot_t))
            return EINVAL;
        fill_snapshot((helio_snapshot_t *)data);
        nbytes = sizeof(helio_snapshot_t);
        break;

    case DCMD_HELIO_GET_INFO: {
        helio_info_t *info = (helio_info_t *)data;

        if (req < sizeof(*info))
            return EINVAL;
        memset(info, 0, sizeof(*info));
        snprintf(info->version, sizeof(info->version), "%s", HELIO_VERSION_STRING);
        snprintf(info->build, sizeof(info->build), "%s %s",
                 __DATE__, __TIME__);
        pthread_mutex_lock(&g_state.lock);
        info->sample_rate_mhz = g_state.last.rate_mhz;
        info->drop_threshold_pct = g_state.drop_threshold_pct;
        info->drop_samples = g_state.drop_samples;
        pthread_mutex_unlock(&g_state.lock);
        info->strings = HELIO_NSTRINGS;
        nbytes = sizeof(*info);
        break;
    }

    case DCMD_HELIO_SET_THRESHOLD: {
        helio_threshold_t *th = (helio_threshold_t *)data;

        if (req < sizeof(*th))
            return EINVAL;
        if (th->drop_threshold_pct < 1 || th->drop_threshold_pct > 90)
            return EINVAL;
        if (th->drop_samples < 1 || th->drop_samples > 1000)
            return EINVAL;
        pthread_mutex_lock(&g_state.lock);
        g_state.drop_threshold_pct = th->drop_threshold_pct;
        g_state.drop_samples = th->drop_samples;
        pthread_mutex_unlock(&g_state.lock);
        if (g_state.logbuf)
            slog2f(g_state.logbuf, HELIO_SLOG_CODE, SLOG2_INFO, "threshold set to %u%% for %u samples",
                   th->drop_threshold_pct, th->drop_samples);
        break;
    }

    case DCMD_HELIO_RESET_BASELINE: {
        int i;

        pthread_mutex_lock(&g_state.lock);
        for (i = 0; i < HELIO_NSTRINGS; i++) {
            g_state.strings[i].baseline_w = 0.0f;
            g_state.strings[i].alert = 0;
            g_state.strings[i].drop_pct = 0.0f;
            g_state.consecutive_low[i] = 0;
        }
        pthread_mutex_unlock(&g_state.lock);
        break;
    }

    case DCMD_HELIO_GET_COUNTERS:
        if (req < sizeof(helio_counters_t))
            return EINVAL;
        pthread_mutex_lock(&g_state.lock);
        *(helio_counters_t *)data = g_state.counters;
        pthread_mutex_unlock(&g_state.lock);
        nbytes = sizeof(helio_counters_t);
        break;

    case DCMD_HELIO_SUBSCRIBE: {
        helio_subscribe_t *sub = (helio_subscribe_t *)data;
        uint32_t active = 0;
        int i;

        if (req < sizeof(*sub))
            return EINVAL;

        pthread_mutex_lock(&g_state.lock);
        g_state.sub_coid = sub->coid;
        g_state.sub_priority = sub->priority;
        g_state.sub_valid = 1;
        for (i = 0; i < HELIO_NSTRINGS; i++)
            active += g_state.strings[i].alert;
        if (active > 0)
            deliver_alert_locked(active);
        pthread_mutex_unlock(&g_state.lock);
        break;
    }

    default:
        return ENOTSUP;
    }

    msg->o.ret_val = 0;
    msg->o.nbytes = (uint32_t)nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + nbytes);
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    helio_snapshot_t snap;
    iofunc_ocb_t *iocb = (iofunc_ocb_t *)ocb;
    char text[2048];
    int n, i;

    if (iocb->offset != 0)
        return 0; /* the whole snapshot is delivered in one read() */

    fill_snapshot(&snap);

    n = snprintf(text, sizeof(text),
                 "{\"seq\":%u,\"uptime_s\":%u,\"total_w\":%.1f,"
                 "\"baseline_w\":%.1f,\"irradiance_wm2\":%.0f,"
                 "\"ambient_c\":%.1f,\"alerts\":%u,\"strings\":[",
                 snap.seq, snap.uptime_s, (double)snap.total_power_w,
                 (double)snap.baseline_total_w, (double)snap.irradiance_wm2,
                 (double)snap.ambient_c, snap.active_alerts);

    for (i = 0; i < HELIO_NSTRINGS && n < (int)sizeof(text) - 128; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n,
                      "%s{\"id\":%u,\"w\":%.1f,\"base_w\":%.1f,"
                      "\"drop_pct\":%.1f,\"alert\":%u}",
                      i ? "," : "", snap.strings[i].string_id,
                      (double)snap.strings[i].power_w,
                      (double)snap.strings[i].baseline_w,
                      (double)snap.strings[i].drop_pct,
                      snap.strings[i].alert);
    }
    n += snprintf(text + n, sizeof(text) - (size_t)n, "]}\n");

    if ((size_t)n > sizeof(text))
        n = (int)sizeof(text);

    if ((size_t)n > (size_t)msg->i.nbytes)
        n = msg->i.nbytes;

    memcpy(ctp->iov->iov_base, text, (size_t)n);
    _IO_SET_READ_NBYTES(ctp, n);
    iocb->offset += n;
    return _RESMGR_NPARTS(1);
}

/* ------------------------------------------------------------------ */
/* threads                                                             */
/* ------------------------------------------------------------------ */

/*
 * Custom messages (sample pushes from helio_acq) can arrive on the dispatch
 * channel, not only on the named channel that sample_thread serves. Handling
 * them here as well means a client reaches the core either way; without this
 * the resource manager answers ENOSYS to the custom type.
 */
static int sample_msg_handler(message_context_t *ctp, int type, unsigned flags, void *handle)
{
    helio_sample_t *sample = (helio_sample_t *)ctp->msg;
    helio_ack_t ack;
    uint32_t alerts = 0;
    int i;

    (void)type;
    (void)flags;
    (void)handle;

    apply_sample(sample);

    pthread_mutex_lock(&g_state.lock);
    g_state.counters.msg_rx_count++;
    for (i = 0; i < HELIO_NSTRINGS; i++)
        alerts += g_state.strings[i].alert;
    pthread_mutex_unlock(&g_state.lock);

    ack.accepted = 1;
    ack.active_alerts = alerts;
    MsgReply(ctp->rcvid, EOK, &ack, sizeof(ack));
    return 0;
}

static int tick_handler(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    struct _pulse *pulse = (struct _pulse *)ctp->msg;
    uint64_t t, jitter;
    uint64_t period = (uint64_t)HELIO_TICK_MS * 1000000ULL;

    (void)code;
    (void)flags;
    (void)handle;
    (void)pulse;

    t = now_ns();

    pthread_mutex_lock(&g_state.lock);
    if (g_state.last_tick_ns != 0) {
        uint64_t expected = g_state.last_tick_ns + period;

        jitter = (t > expected) ? (t - expected) : (expected - t);
        if (g_state.counters.tick_count == 0 || jitter < g_state.counters.tick_jitter_min_ns)
            g_state.counters.tick_jitter_min_ns = jitter;
        if (jitter > g_state.counters.tick_jitter_max_ns)
            g_state.counters.tick_jitter_max_ns = jitter;
        g_state.counters.tick_jitter_avg_ns =
            (g_state.counters.tick_jitter_avg_ns * g_state.counters.tick_count + jitter) /
            (g_state.counters.tick_count + 1);
    }
    g_state.last_tick_ns = t;
    g_state.counters.tick_count++;
    pthread_mutex_unlock(&g_state.lock);

    return 0;
}

static void *sample_thread(void *arg)
{
    name_attach_t *attach;
    struct sched_param sp;

    (void)arg;

    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = HELIO_CORE_PRIORITY;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    attach = name_attach(NULL, HELIO_CORE_NAME, 0);
    if (attach == NULL) {
        fprintf(stderr, "helio_core: name_attach(%s): %s\n",
                HELIO_CORE_NAME, strerror(errno));
        return NULL;
    }

    for (;;) {
        helio_sample_msg_t msg;
        helio_ack_t ack;
        int rcvid;

        rcvid = MsgReceive(attach->chid, &msg, sizeof(msg), NULL);
        if (rcvid == -1) {
            if (errno == EINTR)
                continue;
            break;
        }

        if (rcvid == 0) {
            /* A pulse: only the tick pulse is expected on this channel. */
            continue;
        }

        switch (msg.type) {
        case HELIO_MSG_SAMPLE: {
            uint32_t alerts = 0;
            int i;

            apply_sample(&msg.sample);

            pthread_mutex_lock(&g_state.lock);
            g_state.counters.msg_rx_count++;
            for (i = 0; i < HELIO_NSTRINGS; i++)
                alerts += g_state.strings[i].alert;
            pthread_mutex_unlock(&g_state.lock);

            ack.accepted = 1;
            ack.active_alerts = alerts;
            MsgReply(rcvid, EOK, &ack, sizeof(ack));
            break;
        }

        case HELIO_MSG_PING: {
            /* Used by helio_bench to measure message round-trip latency. */
            helio_ack_t pong;

            pthread_mutex_lock(&g_state.lock);
            g_state.counters.msg_rx_count++;
            pthread_mutex_unlock(&g_state.lock);
            pong.accepted = 1;
            pong.active_alerts = 0;
            MsgReply(rcvid, EOK, &pong, sizeof(pong));
            break;
        }

        default:
            MsgError(rcvid, ENOSYS);
            break;
        }
    }

    name_detach(attach, 0);
    return NULL;
}

int main(int argc, char *argv[])
{
    dispatch_t *dpp;
    dispatch_context_t *ctp;
    resmgr_attr_t resmgr_attr;
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_attr_t attr;
    struct sigevent event;
    struct itimerspec itime;
    struct sched_param sp;
    timer_t timer;
    pthread_t tid;
    int chid, coid_pulse;
    int i;

    memset(&g_state, 0, sizeof(g_state));
    pthread_mutex_init(&g_state.lock, NULL);
    g_state.drop_threshold_pct = 15;
    g_state.drop_samples = 10;
    g_state.start_ns = now_ns();

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0 && i + 1 < argc)
            g_state.drop_threshold_pct = (uint32_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            g_state.drop_samples = (uint32_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "-h") == 0) {
            printf("usage: helio_core [-t drop_threshold_pct] [-n samples]\n");
            return 0;
        }
    }

    log_open();

    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = HELIO_CORE_PRIORITY;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    /*
     * The dispatch channel is created here rather than by dispatch_create()
     * so the same channel can also carry the timer pulses below.
     */
    chid = ChannelCreate(0);
    if (chid == -1) {
        perror("helio_core: ChannelCreate");
        return EXIT_FAILURE;
    }
    coid_pulse = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid_pulse == -1) {
        perror("helio_core: ConnectAttach");
        return EXIT_FAILURE;
    }

    dpp = dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
    if (dpp == NULL) {
        perror("helio_core: dispatch_create_channel");
        return EXIT_FAILURE;
    }

    memset(&resmgr_attr, 0, sizeof(resmgr_attr));
    resmgr_attr.nparts_max = 4;
    resmgr_attr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

    io_funcs.devctl = io_devctl;
    io_funcs.read = io_read;

    if (resmgr_attach(dpp, &resmgr_attr, HELIO_DEV_PATH, 0 /* flags */,
                      _FTYPE_ANY, &connect_funcs, &io_funcs, &attr) == -1) {
        perror("helio_core: resmgr_attach");
        return EXIT_FAILURE;
    }

    /* Route the 1 Hz tick pulse to tick_handler() through the dispatch loop. */
    if (message_attach(dpp, NULL, HELIO_PULSE_TICK, HELIO_PULSE_TICK,
                       tick_handler, NULL) == -1) {
        perror("helio_core: message_attach");
        return EXIT_FAILURE;
    }
    if (message_attach(dpp, NULL, HELIO_MSG_SAMPLE, HELIO_MSG_SUBSCRIBE,
                       sample_msg_handler, NULL) == -1) {
        perror("helio_core: message_attach (sample)");
        return EXIT_FAILURE;
    }

    ctp = dispatch_context_alloc(dpp);
    if (ctp == NULL) {
        perror("helio_core: dispatch_context_alloc");
        return EXIT_FAILURE;
    }

    SIGEV_PULSE_INIT(&event, coid_pulse, SIGEV_PULSE_PRIO_INHERIT, HELIO_PULSE_TICK, 0);
    if (timer_create(CLOCK_MONOTONIC, &event, &timer) == -1) {
        perror("helio_core: timer_create");
        return EXIT_FAILURE;
    }
    /* tv_nsec must stay below one second, so a 1 Hz tick needs tv_sec = 1. */
    itime.it_value.tv_sec = HELIO_TICK_MS / 1000;
    itime.it_value.tv_nsec = (long)(HELIO_TICK_MS % 1000) * 1000000L;
    itime.it_interval = itime.it_value;
    if (timer_settime(timer, 0, &itime, NULL) == -1) {
        perror("helio_core: timer_settime");
        return EXIT_FAILURE;
    }

    if (pthread_create(&tid, NULL, sample_thread, NULL) != 0) {
        perror("helio_core: pthread_create");
        return EXIT_FAILURE;
    }

    printf("helio_core %s: resource manager at %s, channel %s\n",
           HELIO_VERSION_STRING, HELIO_DEV_PATH, HELIO_CORE_NAME);
    printf("helio_core: threshold %u%% over %u samples, tick %d ms\n",
           g_state.drop_threshold_pct, g_state.drop_samples, HELIO_TICK_MS);
    if (g_state.logbuf)
        slog2f(g_state.logbuf, HELIO_SLOG_CODE, SLOG2_INFO, "core started, RM at %s", HELIO_DEV_PATH);

    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            if (errno == EINTR)
                continue;
            perror("helio_core: dispatch_block");
            break;
        }
        dispatch_handler(ctp);
    }

    timer_delete(timer);
    pthread_cancel(tid);
    dispatch_destroy(dpp);
    return EXIT_SUCCESS;
}
