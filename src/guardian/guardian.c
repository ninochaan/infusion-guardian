/*
 * guardian - supervisor / watchdog for pumpctl (QNX 8.0).
 *
 * Registers the name "infusion/guardian" (name_attach) and receives
 * heartbeat pulses from pumpctl every 100 ms. A 50 ms timer pulse drives
 * the check: if no heartbeat for IG_HB_TIMEOUT_MS, the guardian declares
 * a fault, kills the wedged controller if it is still alive, respawns it
 * (dose re-seeded from the last heartbeat value), and logs detection and
 * recovery latency. The guardian itself never dies with the controller -
 * that separation is the microkernel fault-containment story.
 *
 * Usage: guardian [path-to-pumpctl]   (default: pumpctl next to guardian,
 * falling back to /data/bin/pumpctl)
 */
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../common/ig.h"

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static const char *pumpctl_path;
static pid_t child = -1;
static int generation = 0;
static int64_t last_hb_ms = 0;
static int64_t fault_declared_ms = 0;
static int last_dose_ul = 0;
static double last_rate_ml_h = 25.0;
static bool recovering = false;

static void spawn_pumpctl(void) {
    generation++;
    char gen[16], dose[32], rate[32];
    snprintf(gen, sizeof gen, "%d", generation);
    snprintf(dose, sizeof dose, "%.4f", last_dose_ul / 1000.0);
    snprintf(rate, sizeof rate, "%.1f", last_rate_ml_h);
    child = fork();
    if (child == 0) {
        execl(pumpctl_path, "pumpctl", gen, dose, rate, (char *)NULL);
        perror("execl pumpctl");
        _exit(127);
    }
    printf("[guardian] pumpctl spawned: pid %d, generation %d, dose seed %.4f ml\n",
           (int)child, generation, last_dose_ul / 1000.0);
    fflush(stdout);
    last_hb_ms = now_ms();   /* grace period for first heartbeat */
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    pumpctl_path = argc > 1 ? argv[1] : "/data/bin/pumpctl";

    name_attach_t *attach = name_attach(NULL, IG_GUARDIAN_NAME, 0);
    if (!attach) { perror("name_attach"); return 1; }
    printf("[guardian] registered as %s; heartbeat timeout %d ms\n",
           IG_GUARDIAN_NAME, IG_HB_TIMEOUT_MS);

    /* 50 ms check timer delivering pulses to the same channel. */
    int coid = ConnectAttach(0, 0, attach->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, 20, _PULSE_CODE_MINAVAIL, 0);
    timer_t timer;
    timer_create(CLOCK_MONOTONIC, &ev, &timer);
    struct itimerspec its = { {0, 50 * 1000000L}, {0, 50 * 1000000L} };
    timer_settime(timer, 0, &its, NULL);

    spawn_pumpctl();

    struct _pulse pulse;
    for (;;) {
        if (MsgReceivePulse(attach->chid, &pulse, sizeof pulse, NULL) == -1)
            continue;
        int64_t t = now_ms();
        if (pulse.code == IG_PULSE_HB) {
            last_dose_ul = (pulse.value.sival_int & 0xFFFFF) * 10;
            last_rate_ml_h = (pulse.value.sival_int >> 20) / 10.0;
            if (recovering) {
                printf("[guardian] RECOVERED: generation %d heartbeating; "
                       "fault-to-recovery %lld ms, dose preserved at %.4f ml\n",
                       generation, (long long)(t - fault_declared_ms),
                       last_dose_ul / 1000.0);
                fflush(stdout);
                recovering = false;
            }
            last_hb_ms = t;
        } else if (pulse.code == _PULSE_CODE_MINAVAIL) {
            /* Reap a dead controller so it does not linger as a zombie. */
            int status;
            pid_t dead = waitpid(child, &status, WNOHANG);
            bool child_dead = (dead == child) || (child > 0 && kill(child, 0) == -1 && errno == ESRCH);
            if (!recovering && t - last_hb_ms > IG_HB_TIMEOUT_MS) {
                fault_declared_ms = t;
                printf("[guardian] FAULT DETECTED: no heartbeat for %lld ms "
                       "(generation %d, child %s) - restarting controller\n",
                       (long long)(t - last_hb_ms), generation,
                       child_dead ? "dead" : "alive but wedged");
                fflush(stdout);
                if (!child_dead && child > 0) {
                    kill(child, SIGKILL);
                    waitpid(child, &status, 0);
                }
                recovering = true;
                spawn_pumpctl();
            }
        }
    }
    return 0;
}
