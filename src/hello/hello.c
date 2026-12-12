/* hello - pipeline smoke test: proves the QEMU target runs our code. */
#include <stdio.h>
#include <sys/utsname.h>
int main(void) {
    struct utsname u;
    uname(&u);
    printf("hello from QNX: %s %s %s (%s)\n", u.sysname, u.release, u.version, u.machine);
    return 0;
}
