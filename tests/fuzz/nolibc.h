/* In place of the kernel's small C library */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* No Bluetooth and no card here */
#ifndef __NR__llseek
#define __NR__llseek 0
#endif
#define my_syscall3(n, a, b, c)       ((void)(b), (void)(c), -1)
#define my_syscall5(n, a, b, c, d, e) ((void)(b), (void)(c), (void)(d), (void)(e), -1)
