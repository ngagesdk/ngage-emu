/* Which N-Gage this is, and where its system is on the card (ngboot.cpp) */
#ifndef MODEL_H
#define MODEL_H

#include "ng.h"

#define SYSTEM_PATCH "/card/ngboot/update.pat" /* a new system, only what is different: delta.h */
#define SYSTEM_FRESH "/card/ngboot/update.sys" /* what becomes of it */

static int is_qd(void)
{
    static const char qd[] = "nokia,ngage-rh29"; /* the first of several, each with a 0 */
    char b[sizeof qd];
    int fd = open("/sys/firmware/devicetree/base/compatible", O_RDONLY), n;

    if (fd < 0) {
        return 0;
    }
    n = (int)read(fd, b, sizeof b);
    close(fd);
    return n == (int)sizeof qd && !memcmp(b, qd, sizeof qd);
}

#define SYSTEM_NAME  (is_qd() ? "/card/ngboot/qd.bin" : "/card/ngboot/image.bin")
#define SYSTEM_OLD   (is_qd() ? "/card/ngboot/qd.old" : "/card/ngboot/image.old")
#define SYSTEM_OTHER (is_qd() ? "/card/ngboot/image.bin" : "/card/ngboot/qd.bin")

#endif
