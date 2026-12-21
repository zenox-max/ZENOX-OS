/*
 * ZenoxOS argument/environment test program (runtime-based).
 *
 * Validates the initial stack ABI (argc/argv/envp), echoes what it received
 * and exits with a bitmask: 0 = everything consistent.
 */
#include "zxlib.h"

int main(int argc, char **argv, char **envp)
{
    int errors = 0;
    if (argc < 1) {
        errors |= 1;
    }
    if (argv == 0 || argv[argc] != 0) {
        errors |= 2;
    }
    if (envp == 0) {
        errors |= 4;
    }
    int envc = 0;
    while (envp && envp[envc]) {
        envc++;
        if (envc > 64) {
            errors |= 4;
            break;
        }
    }

    printf("args: argc=%d envc=%d\n", argc, envc);
    for (int i = 0; i < argc; i++) {
        if (argv[i] == 0) {
            errors |= 8;
            continue;
        }
        printf("  argv[%d]=\"%s\"\n", i, argv[i]);
        if (strlen(argv[i]) >= 128) {
            errors |= 16;
        }
    }
    for (int i = 0; i < envc; i++) {
        printf("  envp[%d]=\"%s\"\n", i, envp[i]);
        if (strlen(envp[i]) >= 128) {
            errors |= 16;
        }
    }
    return errors;
}
