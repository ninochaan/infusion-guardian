/*
 * dashboard - terminal status display for Infusion Guardian.
 * Reads /dev/infusion (the resource manager) and renders dose, rate,
 * jitter and deadline accounting. When the controller is being restarted
 * the read fails and the dashboard shows RECOVERING instead of stale data.
 *   dashboard [--once] [--seconds N]
 */
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../common/ig.h"

static bool fetch(char *buf, size_t n) {
    int fd = open(IG_DEV_PATH, O_RDONLY);
    if (fd < 0) return false;
    ssize_t r = read(fd, buf, n - 1);
    close(fd);
    if (r <= 0) return false;
    buf[r] = '\0';
    return true;
}

static const char *field(const char *buf, const char *key, char *out, size_t n) {
    const char *p = strstr(buf, key);
    if (!p) { snprintf(out, n, "-"); return out; }
    p += strlen(key);
    size_t i = 0;
    while (p[i] && p[i] != '\n' && i < n - 1) { out[i] = p[i]; i++; }
    out[i] = '\0';
    return out;
}

int main(int argc, char **argv) {
    bool once = false;
    int seconds = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--once") == 0) once = true;
        else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
            seconds = atoi(argv[++i]);
    }
    for (int elapsed = 0;; elapsed++) {
        char buf[1024], v[128];
        if (!once) printf("\033[2J\033[H");
        printf("=== Infusion Guardian ===\n");
        if (fetch(buf, sizeof buf)) {
            printf("state          : %s (generation %s, pid %s)\n",
                   field(buf, "state=", v, sizeof v),
                   field(buf, "generation=", (char[128]){0}, 128),
                   field(buf, "pid=", (char[128]){0}, 128));
            printf("dose rate      : %s ml/h\n", field(buf, "rate_ml_h=", v, sizeof v));
            printf("dose delivered : %s ml\n", field(buf, "dose_ml=", v, sizeof v));
            printf("control ticks  : %s @ %s ms period\n",
                   field(buf, "ticks=", v, sizeof v),
                   field(buf, "period_ms=", (char[128]){0}, 128));
            printf("deadline misses: %s\n", field(buf, "deadline_misses=", v, sizeof v));
            printf("jitter mean/max: %s / %s us\n",
                   field(buf, "jitter_mean_us=", v, sizeof v),
                   field(buf, "jitter_max_us=", (char[128]){0}, 128));
            printf("jitter hist us : %s\n", field(buf, "hist_us=", v, sizeof v));
        } else {
            printf("state          : RECOVERING (controller restarting)\n");
        }
        fflush(stdout);
        if (once || (seconds && elapsed + 1 >= seconds)) break;
        sleep(1);
    }
    return 0;
}
