#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "paging.h"
#include "fd.h"
#include "thread.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROCESS_MAX       8
#define PROCESS_NAME_MAX  16
#define USER_STACK_PAGES  8

/* Initial argument/environment limits. */
#define PROCESS_ARG_MAX       8    /* argv entries, including argv[0] */
#define PROCESS_ENV_MAX       8
#define PROCESS_ARG_STR_MAX   128  /* including the terminating NUL    */
#define PROCESS_ARGS_BYTES_MAX 1024 /* combined strings, NULs included */

/* Lifecycle states. UNUSED is the only state a slot can leave; EXITED is a
 * zombie that keeps its pid/status until its parent waits (or it is orphaned
 * and auto-reaped). "REAPED" is the transition back to UNUSED. */
typedef enum {
    PROCESS_UNUSED = 0,
    PROCESS_NEW,
    PROCESS_READY,
    PROCESS_RUNNING,
    PROCESS_BLOCKED,
    PROCESS_EXITED
} process_state_t;

typedef struct process {
    uint32_t pid;
    char     name[PROCESS_NAME_MAX];
    process_state_t state;
    uint64_t pml4;          /* private address space (kernel mappings shared) */
    uint64_t mapped_pages;  /* private data pages owned                        */
    uint64_t entry;         /* user entry point (stage 5)                     */
    uint64_t stack_top;     /* user stack                                     */
    uint64_t canary_va;     /* per-process private page                       */
    uint64_t mode;          /* user program mode argument                     */
    uint64_t probe;         /* user program probe argument                    */
    uint64_t aux;           /* user program third argument                    */
    uint64_t initial_rsp;   /* entry stack pointer (argc block)               */
    int64_t  exit_status;
    uint32_t exit_valid;
    uint32_t parent_pid;
    bool     reaped;          /* resources released, zombie still present */
    wait_queue_t waiters;     /* parent(s) waiting for termination */
    fd_table_t fds;
} process_t;

typedef struct {
    uint32_t pid;
    uint32_t valid;
    uint64_t status;
} process_exit_record_t;

void      process_init(void);
process_t *process_create(const char *name);
process_t *process_kernel(void);
process_t *process_current(void);
const process_t *process_at(uint32_t index);
uint32_t  process_count(void);

bool process_map_page(process_t *p, uint64_t va, uint64_t flags);
bool process_enter(process_t *p);
bool process_exit(process_t *p);
void process_reap(process_t *p);
void process_destroy(process_t *p);
void process_stats(uint64_t *created, uint64_t *exited, uint64_t *switches);

/* Loads the ELF into a fresh process, maps a user stack and a per-process
 * canary page, then starts a thread that enters ring 3. */
bool process_spawn_user(const char *name, const void *elf, size_t size,
                        uint64_t mode, uint64_t probe, uint64_t *canary_out);

/* Loads an executable file through the VFS and runs it. Returns VFS_OK or
 * VFS_ENOENT / VFS_EINVAL / VFS_ENOEXEC / VFS_ENOMEM / VFS_EIO. */
int  process_spawn_path(const char *path, const char *name, uint64_t mode,
                        uint64_t probe, uint64_t *canary_out);
/* Full VFS spawn interface: argv[0] is conventionally the executable path. */
/* Spawn options: arguments/environment plus optional parent descriptors to
 * install as the child's stdin/stdout (-1 keeps the console). */
typedef struct {
    uint32_t argc;
    const char *const *argv;
    uint32_t envc;
    const char *const *envp;
    int stdin_fd;
    int stdout_fd;
} process_spawn_opts_t;

int  process_spawn_path_opts(const char *path, const char *name,
                             const process_spawn_opts_t *opts, uint64_t *canary_out);
int  process_spawn_path_args(const char *path, const char *name,
                             uint32_t argc, const char *const *argv,
                             uint32_t envc, const char *const *envp,
                             uint64_t *canary_out);
/* Writes the initial user stack block (argc/argv/envp/strings) into a process
 * whose user stack is already mapped and sets initial_rsp. */
int  process_setup_args(process_t *p, uint32_t argc, const char *const *argv,
                        uint32_t envc, const char *const *envp);
/* Validates counts, pointers, lengths, environment entries and the combined
 * size without touching any process. */
int  process_validate_args(uint32_t argc, const char *const *argv,
                           uint32_t envc, const char *const *envp);

void process_record_exit(process_t *p, uint64_t status);
/* Records the exit status and wakes waiters (called on the exiting thread). */
void process_mark_exited(process_t *p, uint64_t status);
/* Waits for a child (pid, or ~0 for any) and reaps its zombie slot.
 * Returns VFS_OK with *status_out / *child_pid_out, or VFS_ECHILD / VFS_ENOMEM. */
int  process_wait(int64_t pid, uint64_t *status_out, uint32_t *child_pid_out);
uint32_t process_children(uint32_t parent_pid);
uint32_t process_last_spawn_pid(void);
uint32_t process_exit_record_count(void);
const process_exit_record_t *process_exit_record(uint32_t index);

#ifdef __cplusplus
}
#endif
