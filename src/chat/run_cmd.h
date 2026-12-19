/* run_cmd.h: runs Quill's generated code in its own process group with a
 * timeout, a memory/size limit and Ctrl-C propagation, instead of popen().
 * Included by quillcode.c and its host test. */
#ifndef QUILL_RUN_CMD_H
#define QUILL_RUN_CMD_H
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef QUILL_RUN_MEM_BYTES
#define QUILL_RUN_MEM_BYTES (128UL * 1024UL * 1024UL)
#endif
#ifndef QUILL_RUN_FSIZE_BYTES
#define QUILL_RUN_FSIZE_BYTES (16UL * 1024UL * 1024UL)
#endif
#ifndef QUILL_RUN_DEFAULT_TIMEOUT
#define QUILL_RUN_DEFAULT_TIMEOUT 30
#endif

typedef struct {
    int started;
    int timed_out;
    int interrupted;
    int exit_code;
    int signaled;
    long elapsed_ms;
} run_result;

static long run_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void run_append_tail(char *tail, size_t tailn, const char *data, size_t len) {
    if (!tail || tailn < 2 || !len) return;
    size_t cur = strlen(tail);
    if (cur + len < tailn) {
        memcpy(tail + cur, data, len);
        tail[cur + len] = 0;
        return;
    }
    if (len >= tailn - 1) {
        memcpy(tail, data + len - (tailn - 1), tailn - 1);
        tail[tailn - 1] = 0;
        return;
    }
    size_t drop = cur + len - (tailn - 1);
    if (drop >= cur) {
        memcpy(tail, data + len - (tailn - 1), tailn - 1);
        tail[tailn - 1] = 0;
    } else {
        memmove(tail, tail + drop, cur - drop);
        memcpy(tail + cur - drop, data, len);
        tail[cur - drop + len] = 0;
    }
}

/* Runs argv with stdout and stderr captured into tail and mirrored to out_fd
 * (pass -1 to discard). timeout_ms <= 0 means no timeout. Returns 0 when the
 * child was run (even if it failed or timed out), -1 on a fork/pipe error. */
static int run_program(char *const argv[], int timeout_ms, volatile sig_atomic_t *interrupted,
                       int out_fd, char *tail, size_t tailn, run_result *res) {
    if (res) memset(res, 0, sizeof *res);
    if (tail && tailn) tail[0] = 0;
    if (!argv || !argv[0]) return -1;
    int pfd[2];
    if (pipe(pfd)) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        setpgid(0, 0);
        struct rlimit rl;
        rl.rlim_cur = rl.rlim_max = (rlim_t)QUILL_RUN_MEM_BYTES;
        setrlimit(RLIMIT_AS, &rl);
        rl.rlim_cur = rl.rlim_max = (rlim_t)QUILL_RUN_FSIZE_BYTES;
        setrlimit(RLIMIT_FSIZE, &rl);
        int nullfd = open("/dev/null", O_RDONLY);
        if (nullfd >= 0) {
            dup2(nullfd, STDIN_FILENO);
            if (nullfd > 2) close(nullfd);
        }
        if (dup2(pfd[1], STDOUT_FILENO) < 0 || dup2(pfd[1], STDERR_FILENO) < 0) _exit(127);
        if (pfd[1] > 2) close(pfd[1]);
        close(pfd[0]);
        signal(SIGINT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        execvp(argv[0], argv);
        _exit(127);
    }
    setpgid(pid, pid);
    close(pfd[1]);
    long start = run_now_ms();
    long deadline = timeout_ms > 0 ? start + timeout_ms : 0;
    int eof = 0, reaped = 0, killed = 0, int_sent = 0, status = 0;
    long int_at = 0;
    char buf[512];
    while (!reaped || !eof) {
        long now = run_now_ms();
        if (timeout_ms > 0 && !killed && !reaped && now >= deadline) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            killed = 1;
            if (res) res->timed_out = 1;
        }
        if (interrupted && *interrupted && !int_sent) {
            kill(-pid, SIGINT);
            int_sent = 1;
            int_at = now;
            if (res) res->interrupted = 1;
        }
        if (int_sent && !killed && !reaped && now - int_at >= 1500) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            killed = 1;
        }
        if (!eof) {
            int wait_ms = 50;
            if (!killed && !reaped && timeout_ms > 0) {
                long left = deadline - now;
                if (left < wait_ms) wait_ms = left > 0 ? (int)left : 0;
            }
            struct pollfd pf = {pfd[0], POLLIN, 0};
            int pr = poll(&pf, 1, wait_ms);
            if (pr > 0) {
                ssize_t n = read(pfd[0], buf, sizeof buf);
                if (n > 0) {
                    if (out_fd >= 0) {
                        ssize_t off = 0;
                        while (off < n) {
                            ssize_t w = write(out_fd, buf + off, (size_t)(n - off));
                            if (w < 0) {
                                if (errno == EINTR) continue;
                                break;
                            }
                            off += w;
                        }
                    }
                    run_append_tail(tail, tailn, buf, (size_t)n);
                } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
                    eof = 1;
                }
            }
        } else {
            if (timeout_ms > 0 && !killed && !reaped) {
                long left = deadline - now;
                if (left <= 0) {
                    kill(-pid, SIGKILL);
                    kill(pid, SIGKILL);
                    killed = 1;
                    if (res) res->timed_out = 1;
                }
            }
            usleep(10000);
        }
        if (!reaped) {
            int st = 0;
            pid_t w = waitpid(pid, &st, WNOHANG);
            if (w == pid) {
                reaped = 1;
                status = st;
            } else if (w < 0 && errno == ECHILD) {
                reaped = 1;
                status = 0;
            }
        }
    }
    close(pfd[0]);
    if (res) {
        res->started = 1;
        res->elapsed_ms = run_now_ms() - start;
        if (WIFEXITED(status)) res->exit_code = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) res->signaled = WTERMSIG(status);
        else res->exit_code = 1;
        if (res->timed_out) res->exit_code = 124;
        else if (res->interrupted) res->exit_code = 130;
    }
    return 0;
}

#endif
