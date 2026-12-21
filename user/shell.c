/*
 * ZenoxOS ring-3 user shell (/SHELL.ELF).
 *
 * Runs entirely in user mode over the system-call ABI: it owns no hardware or
 * filesystem internals. Built-in commands use the VFS syscalls; anything else
 * is looked up on disk and executed as a child process whose exit status is
 * reported.
 */
#include "zxlib.h"
#include <stdbool.h>
#include <stdint.h>

#define LINE_MAX 200
#define ARG_MAX  16
#define PATH_MAX 256
#define MAX_COMPONENTS 64

static char g_cwd[PATH_MAX] = "/";
static char **g_envp;

/* ---------------------------------------------------------------- */
/* Paths                                                            */
/* ---------------------------------------------------------------- */
static void resolve_path(const char *in, char *out, size_t cap)
{
    char joined[PATH_MAX * 2];
    if (in == 0 || in[0] == 0) {
        in = ".";
    }
    if (in[0] == '/') {
        snprintf(joined, sizeof(joined), "%s", in);
    } else if (strcmp(g_cwd, "/") == 0) {
        snprintf(joined, sizeof(joined), "/%s", in);
    } else {
        snprintf(joined, sizeof(joined), "%s/%s", g_cwd, in);
    }

    char *comps[MAX_COMPONENTS];
    int n = 0;
    char *p = joined;
    while (*p) {
        while (*p == '/') {
            p++;
        }
        if (*p == 0) {
            break;
        }
        char *start = p;
        while (*p && *p != '/') {
            p++;
        }
        if (*p) {
            *p++ = 0;
        }
        if (strcmp(start, ".") == 0) {
            continue;
        }
        if (strcmp(start, "..") == 0) {
            if (n > 0) {
                n--;
            }
            continue;
        }
        if (n < MAX_COMPONENTS) {
            comps[n++] = start;
        }
    }
    size_t pos = 0;
    for (int i = 0; i < n; i++) {
        out[pos++] = '/';
        for (const char *c = comps[i]; *c && pos + 1 < cap; c++) {
            out[pos++] = *c;
        }
    }
    if (pos == 0) {
        out[pos++] = '/';
    }
    out[pos] = 0;
}

static int is_dir(const char *path)
{
    zx_stat_t st;
    return zx_stat(path, &st) == 0 && (st.mode & ZX_MODE_DIR);
}

/* ---------------------------------------------------------------- */
/* Input                                                            */
/* ---------------------------------------------------------------- */
static int read_line(char *buf, size_t cap)
{
    size_t n = 0;
    for (;;) {
        char c = 0;
        long r = zx_read(ZX_STDIN, &c, 1);
        if (r < 0) {
            return -1;
        }
        if (r == 0) {
            continue;
        }
        if (c == '\n') {
            putchar('\n');
            buf[n] = 0;
            return (int)n;
        }
        if (c == '\b' || c == 0x7F) {
            if (n > 0) {
                n--;
                printf("\b \b");
            }
            continue;
        }
        if (c == '\r' || c < 0x20) {
            continue;
        }
        if (n + 1 < cap) {
            buf[n++] = c;
            putchar(c);
        }
    }
}

static int tokenize(char *line, char *out[], int max)
{
    int n = 0;
    char *p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == 0) {
            break;
        }
        if (n >= max) {
            break;
        }
        if (*p == '"') {
            p++;
            out[n++] = p;
            while (*p && *p != '"') {
                p++;
            }
            if (*p == '"') {
                *p++ = 0;
            }
        } else {
            out[n++] = p;
            while (*p && *p != ' ' && *p != '\t') {
                p++;
            }
            if (*p) {
                *p++ = 0;
            }
        }
    }
    return n;
}

/* ---------------------------------------------------------------- */
/* Built-ins                                                        */
/* ---------------------------------------------------------------- */
static void cmd_pwd(void)
{
    printf("%s\n", g_cwd);
}

static void cmd_cd(int argc, char **argv)
{
    char path[PATH_MAX];
    resolve_path(argc > 1 ? argv[1] : "/", path, sizeof(path));
    if (!is_dir(path)) {
        printf("cd: %s: not a directory\n", path);
        return;
    }
    strncpy(g_cwd, path, sizeof(g_cwd) - 1);
    g_cwd[sizeof(g_cwd) - 1] = 0;
}

static void cmd_ls(int argc, char **argv)
{
    char path[PATH_MAX];
    resolve_path(argc > 1 ? argv[1] : ".", path, sizeof(path));
    long fd = zx_open(path, ZX_O_RDONLY);
    if (fd < 0) {
        printf("ls: %s: error %ld\n", path, fd);
        return;
    }
    zx_dirent_t ents[8];
    for (;;) {
        long n = zx_getdents(fd, ents, sizeof(ents));
        if (n <= 0) {
            if (n < 0) {
                printf("ls: error %ld\n", n);
            }
            break;
        }
        for (long i = 0; i < n / (long)sizeof(zx_dirent_t); i++) {
            printf("%s%s\n", ents[i].name, (ents[i].mode & ZX_MODE_DIR) ? "/" : "");
        }
    }
    (void)zx_close(fd);
}

static void cmd_cat(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: cat <file>\n");
        return;
    }
    char path[PATH_MAX];
    resolve_path(argv[1], path, sizeof(path));
    long fd = zx_open(path, ZX_O_RDONLY);
    if (fd < 0) {
        printf("cat: %s: error %ld\n", path, fd);
        return;
    }
    char buf[128];
    for (;;) {
        long n = zx_read(fd, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        (void)zx_write(ZX_STDOUT, buf, (zx_u64)n);
    }
    (void)zx_close(fd);
}

static void cmd_mkdir(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: mkdir <dir>\n");
        return;
    }
    char path[PATH_MAX];
    resolve_path(argv[1], path, sizeof(path));
    long r = zx_mkdir(path);
    if (r < 0) {
        printf("mkdir: %s: error %ld\n", path, r);
    }
}

static void cmd_touch(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: touch <file>\n");
        return;
    }
    char path[PATH_MAX];
    resolve_path(argv[1], path, sizeof(path));
    long fd = zx_open(path, ZX_O_RDWR | ZX_O_CREAT);
    if (fd < 0) {
        printf("touch: %s: error %ld\n", path, fd);
        return;
    }
    (void)zx_close(fd);
}

static void cmd_rm(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: rm <file>\n");
        return;
    }
    char path[PATH_MAX];
    resolve_path(argv[1], path, sizeof(path));
    long r = zx_unlink(path);
    if (r < 0) {
        printf("rm: %s: error %ld\n", path, r);
    }
}

static void cmd_rmdir(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: rmdir <dir>\n");
        return;
    }
    char path[PATH_MAX];
    resolve_path(argv[1], path, sizeof(path));
    long r = zx_rmdir(path);
    if (r < 0) {
        printf("rmdir: %s: error %ld\n", path, r);
    }
}

static void cmd_mv(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: mv <old> <new>\n");
        return;
    }
    char a[PATH_MAX];
    char b[PATH_MAX];
    resolve_path(argv[1], a, sizeof(a));
    resolve_path(argv[2], b, sizeof(b));
    long r = zx_rename(a, b);
    if (r < 0) {
        printf("mv: %s -> %s: error %ld\n", a, b, r);
    }
}

static void cmd_stat(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: stat <path>\n");
        return;
    }
    char path[PATH_MAX];
    resolve_path(argv[1], path, sizeof(path));
    zx_stat_t st;
    long r = zx_stat(path, &st);
    if (r < 0) {
        printf("stat: %s: error %ld\n", path, r);
        return;
    }
    printf("%s: %s size=%lu ino=%lu\n", path,
           (st.mode & ZX_MODE_DIR) ? "directory" : "file", st.size, st.ino);
}

static void cmd_clear(void)
{
    for (int i = 0; i < 40; i++) {
        putchar('\n');
    }
}

static void cmd_echo(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        printf("%s%s", i > 1 ? " " : "", argv[i]);
    }
    putchar('\n');
}

static void cmd_ps(void)
{
    zx_procinfo_t list[8];
    long n = zx_proclist(list, 8);
    if (n < 0) {
        printf("ps: error %ld\n", n);
        return;
    }
    static const char *const states[] = { "unused", "new", "ready", "running", "blocked", "exited" };
    printf("  pid ppid state   name\n");
    for (long i = 0; i < n; i++) {
        const char *s = list[i].state < 6 ? states[list[i].state] : "?";
        printf("  %3u %4u %-7s %s\n", list[i].pid, list[i].parent, s, list[i].name);
    }
}

static void cmd_whoami(void)
{
    printf("pid %ld (single-user system, no accounts)\n", zx_getpid());
}

static void cmd_uname(void)
{
    const zx_u64 ver = (zx_u64)zx_info(ZX_INFO_KERNEL_VERSION);
    printf("ZenoxOS %lu.%lu.%lu x86_64\n",
           (ver >> 32) & 0xFFFFul, (ver >> 16) & 0xFFFFul, ver & 0xFFFFul);
    printf("  abi %lu, cpus %lu, tick %lu Hz, page %lu bytes\n",
           (zx_u64)zx_info(ZX_INFO_ABI_VERSION), (zx_u64)zx_info(ZX_INFO_CPU_COUNT),
           (zx_u64)zx_info(ZX_INFO_TICK_HZ), (zx_u64)zx_info(ZX_INFO_PAGE_SIZE));
}

static void cmd_help(void)
{
    printf("built-ins:\n");
    printf("  pwd cd ls cat mkdir touch rm rmdir mv stat\n");
    printf("  clear echo help exit ps whoami uname\n");
    printf("anything else is executed from disk, e.g. /HELLO.ELF or HELLO.ELF\n");
    printf("double quotes group arguments; there is no escaping, redirection or piping\n");
}

/* ---------------------------------------------------------------- */
/* External commands                                                */
/* ---------------------------------------------------------------- */
static void run_external(int argc, char **argv)
{
    char path[PATH_MAX];
    resolve_path(argv[0], path, sizeof(path));

    char *child_argv[ARG_MAX + 1];
    int n = 0;
    child_argv[n++] = path;
    for (int i = 1; i < argc && n < ARG_MAX; i++) {
        child_argv[n++] = argv[i];
    }
    child_argv[n] = 0;

    long pid = zx_spawn(path, child_argv, g_envp);
    if (pid < 0) {
        printf("%s: cannot execute (error %ld)\n", path, pid);
        return;
    }
    zx_u64 status = 0;
    long r = zx_wait(pid, &status);
    if (r != pid) {
        printf("wait failed: %ld\n", r);
        return;
    }
    if ((status & 0x8000000000000000ul) != 0) {
        printf("[%s: terminated by fault, status 0x%lx]\n", argv[0], status);
    } else if (status != 0) {
        printf("[%s: exit status %lu]\n", argv[0], status);
    }
}

/* Returns 0 when the shell should exit. */
static int run_command(int argc, char **argv)
{
    const char *c = argv[0];
    if (strcmp(c, "exit") == 0) {
        return 0;
    } else if (strcmp(c, "pwd") == 0) {
        cmd_pwd();
    } else if (strcmp(c, "cd") == 0) {
        cmd_cd(argc, argv);
    } else if (strcmp(c, "ls") == 0) {
        cmd_ls(argc, argv);
    } else if (strcmp(c, "cat") == 0) {
        cmd_cat(argc, argv);
    } else if (strcmp(c, "mkdir") == 0) {
        cmd_mkdir(argc, argv);
    } else if (strcmp(c, "touch") == 0) {
        cmd_touch(argc, argv);
    } else if (strcmp(c, "rm") == 0) {
        cmd_rm(argc, argv);
    } else if (strcmp(c, "rmdir") == 0) {
        cmd_rmdir(argc, argv);
    } else if (strcmp(c, "mv") == 0) {
        cmd_mv(argc, argv);
    } else if (strcmp(c, "stat") == 0) {
        cmd_stat(argc, argv);
    } else if (strcmp(c, "clear") == 0) {
        cmd_clear();
    } else if (strcmp(c, "echo") == 0) {
        cmd_echo(argc, argv);
    } else if (strcmp(c, "help") == 0) {
        cmd_help();
    } else if (strcmp(c, "ps") == 0) {
        cmd_ps();
    } else if (strcmp(c, "whoami") == 0) {
        cmd_whoami();
    } else if (strcmp(c, "uname") == 0) {
        cmd_uname();
    } else {
        run_external(argc, argv);
    }
    return 1;
}

#define PIPE_STAGES 4

static bool is_builtin_name(const char *name)
{
    static const char *const names[] = {
        "exit", "pwd", "cd", "ls", "cat", "mkdir", "touch", "rm", "rmdir", "mv",
        "stat", "clear", "echo", "help", "ps", "whoami", "uname"
    };
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(name, names[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* Splits on unquoted '|' in place. Returns the stage count or 0 on error. */
static int split_pipeline(char *line, char *stages[], int max)
{
    int n = 0;
    bool in_quote = false;
    stages[n++] = line;
    for (char *p = line; *p; p++) {
        if (*p == '"') {
            in_quote = !in_quote;
        } else if (*p == '|' && !in_quote) {
            *p = 0;
            if (n >= max) {
                return 0;
            }
            stages[n++] = p + 1;
        }
    }
    return in_quote ? 0 : n;
}

/* Runs external commands connected by anonymous pipes. */
static void run_pipeline(int count, char *stages[])
{
    char *args[PIPE_STAGES][ARG_MAX];
    int argc[PIPE_STAGES];
    for (int i = 0; i < count; i++) {
        argc[i] = tokenize(stages[i], args[i], ARG_MAX);
        if (argc[i] == 0) {
            printf("syntax error near '|'\n");
            return; /* syntax is checked for every stage first */
        }
    }
    for (int i = 0; i < count; i++) {
        if (is_builtin_name(args[i][0])) {
            printf("%s: built-in commands cannot be used in a pipeline\n", args[i][0]);
            return;
        }
    }

    long pids[PIPE_STAGES];
    int npids = 0;
    int prev_read = -1;
    for (int i = 0; i < count; i++) {
        int next_read = -1;
        int next_write = -1;
        if (i + 1 < count) {
            int fds[2];
            if (zx_pipe(fds) < 0) {
                printf("pipe failed\n");
                break;
            }
            next_read = fds[0];
            next_write = fds[1];
        }
        char path[PATH_MAX];
        resolve_path(args[i][0], path, sizeof(path));
        char *child_argv[ARG_MAX + 1];
        int n = 0;
        child_argv[n++] = path;
        for (int k = 1; k < argc[i] && n < ARG_MAX; k++) {
            child_argv[n++] = args[i][k];
        }
        child_argv[n] = 0;

        long pid = zx_spawn_stdio(path, child_argv, g_envp, prev_read, next_write);
        if (prev_read >= 0) {
            (void)zx_close(prev_read);
        }
        if (next_write >= 0) {
            (void)zx_close(next_write);
        }
        if (pid < 0) {
            printf("%s: cannot execute\n", args[i][0]);
            if (next_read >= 0) {
                (void)zx_close(next_read);
            }
            prev_read = -1;
            break;
        }
        pids[npids++] = pid;
        prev_read = next_read;
    }
    if (prev_read >= 0) {
        (void)zx_close(prev_read);
    }
    for (int i = 0; i < npids; i++) {
        zx_u64 status = 0;
        if (zx_wait(pids[i], &status) == pids[i] && status != 0) {
            printf("[pipeline stage %d: status 0x%lx]\n", i + 1, (unsigned long)status);
        }
    }
}

int main(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)argv;
    g_envp = envp;
    printf("zenox user shell (ring 3) - type 'help' or 'exit'\n");
    char line[LINE_MAX];
    for (;;) {
        printf("%s> ", g_cwd);
        int n = read_line(line, sizeof(line));
        if (n < 0) {
            printf("\ninput error, leaving the user shell\n");
            break;
        }
        char *stages[PIPE_STAGES];
        int stage_count = split_pipeline(line, stages, PIPE_STAGES);
        if (stage_count == 0) {
            printf("syntax error: unbalanced quote or too many stages\n");
            continue;
        }
        if (stage_count > 1) {
            run_pipeline(stage_count, stages);
            continue;
        }
        char *args[ARG_MAX];
        int c = tokenize(stages[0], args, ARG_MAX);
        if (c == 0) {
            continue;
        }
        if (!run_command(c, args)) {
            break;
        }
    }
    return 0;
}
