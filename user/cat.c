/*
 * ZenoxOS /CAT.ELF: copies standard input to standard output until EOF.
 * Used by the shell pipeline tests and as a general filter.
 */
#include "zxlib.h"

int main(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)argv;
    (void)envp;

    char buf[128];
    for (;;) {
        long n = zx_read(ZX_STDIN, buf, sizeof(buf));
        if (n < 0) {
            return 1;
        }
        if (n == 0) {
            return 0; /* EOF */
        }
        if (zx_write(ZX_STDOUT, buf, (zx_u64)n) < 0) {
            return 1;
        }
    }
}
