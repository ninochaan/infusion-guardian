/*
 * injector - fault-injection and control client for /dev/infusion.
 *   injector hang        wedge the control loop (guardian must restart it)
 *   injector kill        kill the controller outright
 *   injector rate <ml/h> set dose rate
 *   injector pause|resume
 *   injector status      print the status snapshot
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../common/ig.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: injector hang|kill|pause|resume|status|rate <ml/h>\n");
        return 2;
    }
    int fd = open(IG_DEV_PATH, O_RDWR);
    if (fd < 0) { perror("open " IG_DEV_PATH); return 1; }
    if (strcmp(argv[1], "status") == 0) {
        char buf[1024];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0) fwrite(buf, 1, n, stdout);
        return 0;
    }
    char cmd[128];
    if (strcmp(argv[1], "rate") == 0 && argc > 2)
        snprintf(cmd, sizeof cmd, "rate %s\n", argv[2]);
    else
        snprintf(cmd, sizeof cmd, "%s\n", argv[1]);
    if (write(fd, cmd, strlen(cmd)) < 0 && strcmp(argv[1], "kill") != 0) {
        perror("write"); return 1;
    }
    printf("[injector] sent: %s", cmd);
    close(fd);
    return 0;
}
