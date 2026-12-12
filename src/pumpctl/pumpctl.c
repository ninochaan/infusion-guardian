/*
 * pumpctl - infusion-pump control process (QNX 8.0).
 *
 * A periodic control loop driven by a QNX timer that delivers pulses to a
 * channel (native message passing, no polling). Each 10 ms tick meters one
 * dose quantum and records wake-up lateness into jitter statistics
 * (mean / max / histogram / deadline misses) measured with ClockCycles().
 * The loop thread runs SCHED_FIFO at fixed priority.
 *
 * The pump's control surface is a resource manager at /dev/infusion:
 *   read            -> status snapshot (key=value lines)
 *   write "rate X"  -> set dose rate in ml/h
 *   write "pause" / "resume"
 *   write "hang"    -> fault injection: control loop wedges for 30 s
 *   write "kill"    -> fault injection: process dies immediately
 *   devctl DCMD_IG_STATUS -> same snapshot, binary-safe path
 *
 * Every 100 ms the loop sends a heartbeat pulse to the guardian
 * (name_open "infusion/guardian"). If heartbeats stop, the guardian
 * restarts this process; dose state is re-seeded from the guardian via
 * argv so delivered dose survives a restart.
 */
#include <errno.h>
#include <devctl.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iofunc.h>   /* before dispatch/resmgr: sets RESMGR_OCB_T */
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/stat.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>
#include "../common/ig.h"

typedef char ig_status_t[1024];
#define DCMD_IG_STATUS __DIOTF(_DCMD_MISC, 1, ig_status_t)

static struct {
    pthread_mutex_t lock;
    double   rate_ml_h;
    double   dose_ml;
    uint64_t ticks;
    uint64_t misses;
    double   jitter_sum_us;
    double   jitter_max_us;
    uint64_t hist[6];        /* <10us <50 <100 <500 <1000 >=1000 */
    bool     paused;
    atomic_int hang;         /* set by resmgr thread, seen by loop */
    int      generation;
} S = { PTHREAD_MUTEX_INITIALIZER, 25.0, 0.0, 0, 0, 0.0, 0.0, {0}, false, 0, 1 };

static uint64_t cps;         /* ClockCycles per second */

static int hist_bucket(double us) {
    if (us < 10) return 0;
    if (us < 50) return 1;
    if (us < 100) return 2;
    if (us < 500) return 3;
    if (us < 1000) return 4;
    return 5;
}

static int format_status(char *buf, size_t n) {
    pthread_mutex_lock(&S.lock);
    double mean = S.ticks ? S.jitter_sum_us / (double)S.ticks : 0.0;
    int len = snprintf(buf, n,
        "state=%s\n"
        "generation=%d\n"
        "pid=%d\n"
        "rate_ml_h=%.2f\n"
        "dose_ml=%.4f\n"
        "ticks=%" PRIu64 "\n"
        "period_ms=%d\n"
        "deadline_misses=%" PRIu64 "\n"
        "jitter_mean_us=%.1f\n"
        "jitter_max_us=%.1f\n"
        "hist_us=<10:%" PRIu64 " <50:%" PRIu64 " <100:%" PRIu64
        " <500:%" PRIu64 " <1000:%" PRIu64 " >=1000:%" PRIu64 "\n",
        S.paused ? "paused" : "running", S.generation, (int)getpid(),
        S.rate_ml_h, S.dose_ml, S.ticks, IG_PERIOD_MS, S.misses,
        mean, S.jitter_max_us,
        S.hist[0], S.hist[1], S.hist[2], S.hist[3], S.hist[4], S.hist[5]);
    pthread_mutex_unlock(&S.lock);
    return len;
}

static void handle_command(const char *cmd) {
    double rate;
    if (sscanf(cmd, "rate %lf", &rate) == 1 && rate >= 0.0 && rate <= 1000.0) {
        pthread_mutex_lock(&S.lock); S.rate_ml_h = rate; pthread_mutex_unlock(&S.lock);
        printf("[pumpctl] dose rate set to %.2f ml/h\n", rate); fflush(stdout);
    } else if (strncmp(cmd, "pause", 5) == 0) {
        pthread_mutex_lock(&S.lock); S.paused = true; pthread_mutex_unlock(&S.lock);
        printf("[pumpctl] paused\n"); fflush(stdout);
    } else if (strncmp(cmd, "resume", 6) == 0) {
        pthread_mutex_lock(&S.lock); S.paused = false; pthread_mutex_unlock(&S.lock);
        printf("[pumpctl] resumed\n"); fflush(stdout);
    } else if (strncmp(cmd, "hang", 4) == 0) {
        printf("[pumpctl] FAULT INJECTED: control loop wedging\n"); fflush(stdout);
        atomic_store(&S.hang, 1);
    } else if (strncmp(cmd, "kill", 4) == 0) {
        printf("[pumpctl] FAULT INJECTED: dying now\n"); fflush(stdout);
        _exit(42);
    }
}

/* ---- resource manager: /dev/infusion ---- */
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    char buf[1024];
    int len = format_status(buf, sizeof buf);
    if (ocb->offset >= len) { _IO_SET_READ_NBYTES(ctp, 0); return _RESMGR_NPARTS(0); }
    int n = len - (int)ocb->offset;
    if (n > (int)msg->i.nbytes) n = (int)msg->i.nbytes;
    resmgr_msgwrite(ctp, buf + ocb->offset, n, 0);
    ocb->offset += n;
    _IO_SET_READ_NBYTES(ctp, n);
    return _RESMGR_NPARTS(0);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    (void)ocb;
    char buf[128] = {0};
    int n = msg->i.nbytes < (int)sizeof buf - 1 ? msg->i.nbytes : (int)sizeof buf - 1;
    resmgr_msgread(ctp, buf, n, sizeof msg->i);
    handle_command(buf);
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return _RESMGR_NPARTS(0);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb) {
    (void)ocb;
    if (msg->i.dcmd != DCMD_IG_STATUS) return ENOSYS;
    char buf[1024];
    int len = format_status(buf, sizeof buf);
    resmgr_msgwrite(ctp, buf, len, sizeof msg->o);
    msg->o.ret_val = len;
    msg->o.nbytes = len;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
}

static void *resmgr_thread(void *arg) {
    (void)arg;
    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); exit(1); }
    resmgr_attr_t rattr = {0};
    rattr.nparts_max = 1; rattr.msg_max_size = 2048;
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.write = io_write;
    io_funcs.devctl = io_devctl;
    iofunc_attr_t attr;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    if (resmgr_attach(dpp, &rattr, IG_DEV_PATH, _FTYPE_ANY, 0,
                      &connect_funcs, &io_funcs, &attr) == -1) {
        perror("resmgr_attach " IG_DEV_PATH); exit(1);
    }
    printf("[pumpctl] resource manager attached at %s (pid %d, generation %d)\n",
           IG_DEV_PATH, (int)getpid(), S.generation);
    fflush(stdout);
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        ctp = dispatch_block(ctp);
        if (ctp) dispatch_handler(ctp);
    }
    return NULL;
}

/* ---- real-time control loop ---- */
static void *control_thread(void *arg) {
    (void)arg;
    struct sched_param sp = { .sched_priority = 30 };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0)
        perror("[pumpctl] SCHED_FIFO (continuing at default priority)");

    int chid = ChannelCreate(0);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, 30, _PULSE_CODE_MINAVAIL, 0);
    timer_t timer;
    timer_create(CLOCK_MONOTONIC, &ev, &timer);
    struct itimerspec its = { {0, IG_PERIOD_MS * 1000000L},
                              {0, IG_PERIOD_MS * 1000000L} };
    timer_settime(timer, 0, &its, NULL);

    int guardian = name_open(IG_GUARDIAN_NAME, 0);  /* may fail; retried below */
    uint64_t period_cycles = cps * IG_PERIOD_MS / 1000;
    uint64_t expected = ClockCycles() + period_cycles;
    struct _pulse pulse;

    for (;;) {
        if (MsgReceivePulse(chid, &pulse, sizeof pulse, NULL) == -1) continue;
        uint64_t now = ClockCycles();
        if (atomic_load(&S.hang)) {
            /* Simulated wedged driver: loop stops, heartbeats stop. */
            for (;;) sleep(30);
        }
        double late_us = now > expected
            ? (double)(now - expected) * 1e6 / (double)cps : 0.0;
        /* Re-sync expectation; count whole missed periods as misses. */
        uint64_t missed = 0;
        while (expected + period_cycles <= now) { expected += period_cycles; missed++; }
        expected += period_cycles;

        pthread_mutex_lock(&S.lock);
        S.ticks++;
        if (missed > 0 || late_us >= IG_PERIOD_MS * 1000.0) S.misses += missed ? missed : 1;
        S.jitter_sum_us += late_us;
        if (late_us > S.jitter_max_us) S.jitter_max_us = late_us;
        S.hist[hist_bucket(late_us)]++;
        if (!S.paused)
            S.dose_ml += S.rate_ml_h * (IG_PERIOD_MS / 3600000.0);
        uint64_t ticks = S.ticks;
        double dose = S.dose_ml;
        double rate = S.rate_ml_h;
        pthread_mutex_unlock(&S.lock);

        if (ticks % IG_HB_EVERY == 0) {
            if (guardian < 0) guardian = name_open(IG_GUARDIAN_NAME, 0);
            if (guardian >= 0) {
                /* Pulse value packs dose (10-microlitre units, low 20
                   bits) and rate (0.1 ml/h units, high 12 bits) so the
                   guardian can re-seed a restarted controller losslessly. */
                int packed = ((int)(rate * 10.0) << 20) |
                             ((int)(dose * 100.0) & 0xFFFFF);
                if (MsgSendPulse(guardian, 20, IG_PULSE_HB, packed) == -1) {
                    name_close(guardian); guardian = -1;
                }
            }
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    /* argv: [generation] [dose_ml_seed] - supplied by the guardian. */
    if (argc > 1) S.generation = atoi(argv[1]);
    if (argc > 2) S.dose_ml = atof(argv[2]);
    if (argc > 3) S.rate_ml_h = atof(argv[3]);
    cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("[pumpctl] starting: generation %d, dose seed %.4f ml, period %d ms\n",
           S.generation, S.dose_ml, IG_PERIOD_MS);
    pthread_t rm, ctl;
    pthread_create(&rm, NULL, resmgr_thread, NULL);
    pthread_create(&ctl, NULL, control_thread, NULL);
    pthread_join(ctl, NULL);
    return 0;
}
