/* sh4check IN OUT ADDRESS: runs the SH-4 program in IN, made for that address,
 * in the simulator and writes the memory afterwards: for sh4check.py. */
#include "sh4sim.h"

#include <stdio.h>
#include <stdlib.h>

static u8 memory[64u << 20];

static FILE *open_file(const char *path, const char *mode)
{
#ifdef _MSC_VER
    FILE *f;
    return fopen_s(&f, path, mode) ? NULL : f;
#else
    return fopen(path, mode);
#endif
}

int main(int argc, char **argv)
{
    static Sh4 s;
    FILE *f = argc == 4 ? open_file(argv[1], "rb") : NULL;
    size_t n;
    int ok;
    if (!f) {
        fprintf(stderr, "sh4check IN OUT ADDRESS\n");
        return 1;
    }
    n = fread(memory, 1, sizeof memory, f);
    fclose(f);
    s.base = memory;
    s.size = (u32)n;
    s.from = s.pc = (u32)strtoul(argv[3], NULL, 16);
    s.stop = 1;
    ok = sh4_sim_run(&s);
    f = open_file(argv[2], "wb");
    if (!f) {
        return 1;
    }
    ok &= fwrite(memory, 1, n, f) == n;
    fclose(f);
    return !ok;
}
