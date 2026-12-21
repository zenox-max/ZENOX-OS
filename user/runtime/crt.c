#include "start.h"

/*
 * Runtime entry point. The kernel enters _start with RSP pointing at the
 * initial stack block (argc, argv, envp, strings) and RSP % 16 == 8; start.h
 * parses it, aligns the stack and calls main(argc, argv, envp). main's return
 * value becomes the process exit status.
 */

ZX_START_ENTRY
