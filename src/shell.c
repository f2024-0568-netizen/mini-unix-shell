/*
 * Mini Unix Shell - Step 5
 * Adds: background jobs (&), job control (jobs, fg, bg), Ctrl+Z,
 * process groups, and cleanup of finished background processes.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <errno.h>
#include <limits.h>

#define MAX_ARGS 64
#define MAX_HISTORY 100
#define MAX_CMDS (MAX_ARGS / 2 + 1)
#define MAX_JOBS 32

static int interactive;         /* 1 if stdin is a terminal */
static pid_t shell_pid;
static pid_t shell_pgid;

/* ---------- history ---------- */

static char *history[MAX_HISTORY];
static int history_count = 0;

static void add_history(const char *line)
{
    char *copy = strdup(line);
    size_t len = strlen(copy);
    while (len > 0 && (copy[len - 1] == '\n' || copy[len - 1] == '\r' || copy[len - 1] == ' '))
        copy[--len] = '\0';
    if (len == 0) { free(copy); return; }

    if (history_count == MAX_HISTORY) {
        free(history[0]);
        memmove(history, history + 1, (MAX_HISTORY - 1) * sizeof(char *));
        history_count--;
    }
    history[history_count++] = copy;
}

static void print_history(void)
{
    for (int i = 0; i < history_count; i++)
        printf("%4d  %s\n", i + 1, history[i]);
}

/* ---------- job table ---------- */

struct job {
    int used;
    int id;
    pid_t pgid;
    pid_t pids[MAX_CMDS];
    int nprocs;                 /* processes in the job            */
    int alive;                  /* processes that have not exited  */
    int stopped;                /* 1 if the job is stopped (Ctrl+Z) */
    int bg;                     /* 1 if running in the background  */
    int stop_notify;            /* print a "Stopped" message soon  */
    int last_status;            /* wait status of the last process */
    char cmd[256];
};

static struct job jobs[MAX_JOBS];

static int jobs_full(void)
{
    for (int i = 0; i < MAX_JOBS; i++)
        if (!jobs[i].used)
            return 0;
    return 1;
}

static struct job *add_job(pid_t pgid, pid_t *pids, int n, const char *cmd, int bg)
{
    int maxid = 0;
    for (int i = 0; i < MAX_JOBS; i++)
        if (jobs[i].used && jobs[i].id > maxid)
            maxid = jobs[i].id;

    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].used)
            continue;
        struct job *j = &jobs[i];
        memset(j, 0, sizeof *j);
        j->used = 1;
        j->id = maxid + 1;
        j->pgid = pgid;
        j->nprocs = n;
        j->alive = n;
        j->bg = bg;
        memcpy(j->pids, pids, n * sizeof(pid_t));
        snprintf(j->cmd, sizeof j->cmd, "%s", cmd);
        return j;
    }
    return NULL;
}

static struct job *find_job_by_pid(pid_t pid)
{
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].used)
            continue;
        for (int k = 0; k < jobs[i].nprocs; k++)
            if (jobs[i].pids[k] == pid)
                return &jobs[i];
    }
    return NULL;
}

static struct job *find_job_by_id(int id)
{
    for (int i = 0; i < MAX_JOBS; i++)
        if (jobs[i].used && jobs[i].id == id)
            return &jobs[i];
    return NULL;
}

static struct job *latest_job(void)
{
    struct job *best = NULL;
    for (int i = 0; i < MAX_JOBS; i++)
        if (jobs[i].used && (best == NULL || jobs[i].id > best->id))
            best = &jobs[i];
    return best;
}

static void remove_job(struct job *j)
{
    j->used = 0;
}

/* Record a wait status for one process of a job. */
static void update_job_status(pid_t pid, int status)
{
    struct job *j = find_job_by_pid(pid);
    if (j == NULL)
        return;
    if (WIFSTOPPED(status)) {
        if (!j->stopped) {
            j->stopped = 1;
            j->stop_notify = 1;
        }
    } else if (WIFCONTINUED(status)) {
        j->stopped = 0;
    } else {                                /* exited or killed */
        j->alive--;
        if (pid == j->pids[j->nprocs - 1])
            j->last_status = status;
    }
}

/* Text describing how a finished job ended: "Done", "Exit 2", "Terminated"... */
static void describe_end(int status, char *out, size_t size)
{
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        snprintf(out, size, "Done");
    else if (WIFEXITED(status))
        snprintf(out, size, "Exit %d", WEXITSTATUS(status));
    else if (WIFSIGNALED(status))
        snprintf(out, size, "%s", strsignal(WTERMSIG(status)));
    else
        snprintf(out, size, "Done");
}

/*
 * Collect finished/stopped background processes without blocking and
 * print a short message for each job that changed. Called before every
 * prompt, so finished background jobs never turn into zombies.
 */
static void reap_jobs(void)
{
    int status;
    pid_t pid;

    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED)) > 0)
        update_job_status(pid, status);

    for (int i = 0; i < MAX_JOBS; i++) {
        struct job *j = &jobs[i];
        if (!j->used)
            continue;
        if (j->alive == 0) {
            char how[64];
            describe_end(j->last_status, how, sizeof how);
            printf("[%d]  %s  %s\n", j->id, how, j->cmd);
            remove_job(j);
        } else if (j->stop_notify) {
            printf("[%d]  Stopped  %s\n", j->id, j->cmd);
            j->stop_notify = 0;
        }
    }
}

/* Block until the job has finished or has been stopped. */
static void wait_for_job(struct job *j)
{
    while (j->alive > 0 && !j->stopped) {
        int status;
        pid_t pid = waitpid(-j->pgid, &status, WUNTRACED);
        if (pid < 0) {
            if (errno == EINTR)
                continue;
            j->alive = 0;                   /* no children left */
            break;
        }
        update_job_status(pid, status);
    }
}

/* After a foreground job ends or stops: take the terminal back, report. */
static void finish_foreground(struct job *j)
{
    if (interactive)
        tcsetpgrp(STDIN_FILENO, shell_pgid);

    if (j->alive == 0) {
        int st = j->last_status;
        if (WIFSIGNALED(st)) {
            int sig = WTERMSIG(st);
            if (sig == SIGINT)
                printf("\n");
            else if (sig != SIGPIPE)
                printf("%s\n", strsignal(sig));
        }
        remove_job(j);
    } else if (j->stopped) {
        printf("\n[%d]  Stopped  %s\n", j->id, j->cmd);
        j->stop_notify = 0;
        j->bg = 0;
    }
}

/* ---------- parser ---------- */

static int is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int is_operator_char(char c)
{
    return c == '<' || c == '>' || c == '|' || c == '&';
}

/*
 * Split a line into words. Results are written into buf (which must be at
 * least 2*strlen(line)+2 bytes); args[] points into buf.
 *  - words are separated by spaces/tabs
 *  - "double quotes" and 'single quotes' keep spaces inside one word
 *  - backslash escapes the next character (outside single quotes)
 *  - unquoted <  >  >>  |  &  become operator tokens (is_op[i] = 1), even
 *    without spaces around them: echo hi>file
 * Returns the number of tokens, or -1 on an unclosed quote.
 */
static int parse_line(const char *line, char *buf, char **args, int *is_op)
{
    int n = 0;
    const char *r = line;
    char *w = buf;

    while (*r) {
        while (is_space(*r))
            r++;
        if (*r == '\0')
            break;
        if (n >= MAX_ARGS - 1) {
            fprintf(stderr, "minishell: too many arguments\n");
            break;
        }

        args[n] = w;
        is_op[n] = 0;

        if (is_operator_char(*r)) {                 /* operator token */
            is_op[n] = 1;
            *w++ = *r;
            if (*r == '>' && r[1] == '>') {
                *w++ = '>';
                r++;
            }
            r++;
            *w++ = '\0';
            n++;
            continue;
        }

        char quote = 0;                             /* normal word */
        while (*r) {
            if (quote) {
                if (*r == quote) { quote = 0; r++; }
                else if (quote == '"' && *r == '\\' && r[1]) { r++; *w++ = *r++; }
                else *w++ = *r++;
            } else {
                if (*r == '"' || *r == '\'') { quote = *r; r++; }
                else if (*r == '\\' && r[1]) { r++; *w++ = *r++; }
                else if (is_space(*r) || is_operator_char(*r)) break;
                else *w++ = *r++;
            }
        }
        if (quote) {
            fprintf(stderr, "minishell: unclosed quote\n");
            return -1;
        }
        *w++ = '\0';
        n++;
    }
    args[n] = NULL;
    return n;
}

/* ---------- redirection ---------- */

/*
 * Walk through the tokens, open the files and dup2() them onto
 * stdin/stdout. Removes the operator and file name from args.
 * Returns 0 on success, -1 on error (message already printed).
 */
static int apply_redirs(char **args, int *is_op, int *n)
{
    int out = 0;
    for (int i = 0; i < *n; i++) {
        if (!is_op[i]) {
            args[out] = args[i];
            is_op[out] = 0;
            out++;
            continue;
        }
        const char *op = args[i];
        if (i + 1 >= *n || is_op[i + 1]) {
            fprintf(stderr, "minishell: syntax error near '%s'\n", op);
            return -1;
        }
        const char *file = args[++i];
        int fd, target;
        if (op[0] == '<') {
            fd = open(file, O_RDONLY);
            target = STDIN_FILENO;
        } else {
            int flags = O_WRONLY | O_CREAT | (op[1] == '>' ? O_APPEND : O_TRUNC);
            fd = open(file, flags, 0644);
            target = STDOUT_FILENO;
        }
        if (fd < 0) {
            fprintf(stderr, "minishell: %s: %s\n", file, strerror(errno));
            return -1;
        }
        dup2(fd, target);
        close(fd);
    }
    args[out] = NULL;
    *n = out;
    return 0;
}

/* ---------- built-ins ---------- */

static int is_builtin(const char *name)
{
    static const char *names[] = { "exit", "cd", "pwd", "history", "help",
                                   "jobs", "fg", "bg", NULL };
    for (int i = 0; names[i]; i++)
        if (strcmp(name, names[i]) == 0)
            return 1;
    return 0;
}

/* Called when the shell quits: stop leftover jobs, free memory. */
static void shutdown_shell(void)
{
    if (getpid() != shell_pid)              /* never from a child process */
        return;
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].used) {
            kill(-jobs[i].pgid, SIGHUP);
            kill(-jobs[i].pgid, SIGCONT);
        }
    }
    for (int i = 0; i < history_count; i++)
        free(history[i]);
    history_count = 0;
}

/* "%2", "2" or nothing (= most recent job). */
static struct job *job_from_arg(const char *arg, const char *who)
{
    struct job *j;
    if (arg == NULL) {
        j = latest_job();
    } else {
        if (*arg == '%')
            arg++;
        j = find_job_by_id(atoi(arg));
    }
    if (j == NULL)
        fprintf(stderr, "%s: no such job\n", who);
    return j;
}

static void builtin_jobs(void)
{
    reap_jobs();
    for (int i = 0; i < MAX_JOBS; i++) {
        struct job *j = &jobs[i];
        if (!j->used)
            continue;
        printf("[%d]  %-8s %s%s\n", j->id, j->stopped ? "Stopped" : "Running",
               j->cmd, (j->bg && !j->stopped) ? " &" : "");
    }
}

static void builtin_fg(char **args)
{
    reap_jobs();
    struct job *j = job_from_arg(args[1], "fg");
    if (j == NULL)
        return;
    printf("%s\n", j->cmd);
    fflush(stdout);
    j->bg = 0;
    if (interactive)
        tcsetpgrp(STDIN_FILENO, j->pgid);
    if (j->stopped) {
        j->stopped = 0;
        j->stop_notify = 0;
        kill(-j->pgid, SIGCONT);
    }
    wait_for_job(j);
    finish_foreground(j);
}

static void builtin_bg(char **args)
{
    reap_jobs();
    struct job *j = job_from_arg(args[1], "bg");
    if (j == NULL)
        return;
    if (!j->stopped) {
        fprintf(stderr, "bg: job %d is already running\n", j->id);
        return;
    }
    j->stopped = 0;
    j->stop_notify = 0;
    j->bg = 1;
    kill(-j->pgid, SIGCONT);
    printf("[%d]  %s &\n", j->id, j->cmd);
}

static void run_builtin(char **args)
{
    if (strcmp(args[0], "exit") == 0) {
        shutdown_shell();
        exit(0);
    } else if (strcmp(args[0], "cd") == 0) {
        const char *dir = args[1] ? args[1] : getenv("HOME");
        if (dir == NULL || chdir(dir) != 0)
            fprintf(stderr, "cd: %s: %s\n", dir ? dir : "(no HOME)", strerror(errno));
    } else if (strcmp(args[0], "pwd") == 0) {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof cwd))
            printf("%s\n", cwd);
        else
            perror("pwd");
    } else if (strcmp(args[0], "history") == 0) {
        print_history();
    } else if (strcmp(args[0], "jobs") == 0) {
        builtin_jobs();
    } else if (strcmp(args[0], "fg") == 0) {
        builtin_fg(args);
    } else if (strcmp(args[0], "bg") == 0) {
        builtin_bg(args);
    } else if (strcmp(args[0], "help") == 0) {
        printf("Mini shell built-ins: cd [dir], pwd, history, jobs, fg [%%n], bg [%%n], help, exit\n"
               "Quotes: echo \"hello   world\"\n"
               "Redirection: cmd > file, cmd >> file, cmd < file\n"
               "Pipes: cmd1 | cmd2 | cmd3\n"
               "Background: cmd &    Ctrl+Z stops a job, then use bg or fg\n"
               "Ctrl+C stops the running command, Ctrl+D exits the shell.\n");
    }
}

/* Run a built-in in the shell itself with redirection, then restore stdin/stdout. */
static void run_builtin_redirected(char **args, int *is_op, int n)
{
    fflush(stdout);
    int saved_in = dup(STDIN_FILENO);
    int saved_out = dup(STDOUT_FILENO);

    if (apply_redirs(args, is_op, &n) == 0 && args[0] != NULL)
        run_builtin(args);

    fflush(stdout);
    dup2(saved_in, STDIN_FILENO);
    dup2(saved_out, STDOUT_FILENO);
    close(saved_in);
    close(saved_out);
}

/* ---------- running commands (single command or pipeline) ---------- */

/*
 * Run  cmd1 | cmd2 | ... | cmdN  as one job.
 * seg_start[k] / seg_len[k] say where command k lives in args[] / is_op[].
 * All processes of the job share one process group, so the terminal can be
 * handed to the job and signals (Ctrl+C, Ctrl+Z) reach the whole pipeline.
 */
static void run_pipeline(char **args, int *is_op, int *seg_start, int *seg_len,
                         int ncmds, int bg, const char *cmdtext)
{
    int fds[MAX_CMDS][2];
    pid_t pids[MAX_CMDS];

    if (jobs_full()) {
        fprintf(stderr, "minishell: too many jobs\n");
        return;
    }

    fflush(stdout);
    for (int k = 0; k < ncmds - 1; k++) {
        if (pipe(fds[k]) < 0) {
            perror("pipe");
            for (int j = 0; j < k; j++) { close(fds[j][0]); close(fds[j][1]); }
            return;
        }
    }

    pid_t pgid = 0;
    int started = 0;
    for (int k = 0; k < ncmds; k++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            break;
        }
        if (pid == 0) {                                   /* child k */
            setpgid(0, k == 0 ? 0 : pgid);                /* join the job's group */
            if (interactive && !bg)
                tcsetpgrp(STDIN_FILENO, getpgrp());       /* foreground: get terminal */
            signal(SIGINT, SIG_DFL);
            signal(SIGTSTP, SIG_DFL);
            signal(SIGTTIN, SIG_DFL);
            signal(SIGTTOU, SIG_DFL);

            if (bg && k == 0) {                           /* background: no keyboard input */
                int nul = open("/dev/null", O_RDONLY);
                if (nul >= 0) { dup2(nul, STDIN_FILENO); close(nul); }
            }
            if (k > 0)
                dup2(fds[k - 1][0], STDIN_FILENO);
            if (k < ncmds - 1)
                dup2(fds[k][1], STDOUT_FILENO);
            for (int j = 0; j < ncmds - 1; j++) {         /* close every pipe end */
                close(fds[j][0]);
                close(fds[j][1]);
            }

            char **cargs = args + seg_start[k];
            int *cop = is_op + seg_start[k];
            int cn = seg_len[k];
            if (apply_redirs(cargs, cop, &cn) < 0)
                _exit(1);
            if (cargs[0] == NULL)
                _exit(0);
            if (is_builtin(cargs[0])) {
                run_builtin(cargs);
                fflush(stdout);
                _exit(0);
            }
            execvp(cargs[0], cargs);
            fprintf(stderr, "%s: command not found\n", cargs[0]);
            _exit(127);
        }
        if (k == 0)
            pgid = pid;
        setpgid(pid, pgid);                               /* also set from parent (race) */
        pids[started++] = pid;
    }

    for (int j = 0; j < ncmds - 1; j++) {                 /* parent: close all ends */
        close(fds[j][0]);
        close(fds[j][1]);
    }
    if (started == 0)
        return;

    struct job *j = add_job(pgid, pids, started, cmdtext, bg);
    if (bg) {
        printf("[%d] %d\n", j->id, (int)pgid);
        return;
    }
    if (interactive)
        tcsetpgrp(STDIN_FILENO, pgid);
    wait_for_job(j);
    finish_foreground(j);
}

/*
 * Split the tokens at '|' into commands. Returns the number of commands,
 * or 0 after printing an error for an empty command (| ls, ls |, ls | | wc).
 */
static int split_segments(char **args, int *is_op, int n, int *seg_start, int *seg_len)
{
    int ncmds = 0, start = 0;

    for (int i = 0; i <= n; i++) {
        if (i == n || (is_op[i] && args[i][0] == '|')) {
            if (i == start) {
                fprintf(stderr, "minishell: syntax error near '|'\n");
                return 0;
            }
            if (ncmds >= MAX_CMDS) {
                fprintf(stderr, "minishell: too many commands in pipeline\n");
                return 0;
            }
            seg_start[ncmds] = start;
            seg_len[ncmds] = i - start;
            ncmds++;
            if (i < n)
                args[i] = NULL;                           /* terminate this command */
            start = i + 1;
        }
    }
    return ncmds;
}

/* Copy the line for the job table: no newline, no trailing '&'. */
static void make_cmdtext(const char *line, int bg, char *out, size_t size)
{
    snprintf(out, size, "%s", line);
    size_t len = strlen(out);
    while (len > 0 && is_space(out[len - 1]))
        out[--len] = '\0';
    if (bg && len > 0 && out[len - 1] == '&') {
        out[--len] = '\0';
        while (len > 0 && is_space(out[len - 1]))
            out[--len] = '\0';
    }
}

static void execute_line(const char *line, char **args, int *is_op, int n)
{
    int bg = 0;

    for (int i = 0; i < n; i++) {                         /* look for '&' */
        if (is_op[i] && args[i][0] == '&') {
            if (i != n - 1 || n == 1) {
                fprintf(stderr, "minishell: syntax error near '&'\n");
                return;
            }
            bg = 1;
            args[i] = NULL;
            n--;
        }
    }

    int seg_start[MAX_CMDS], seg_len[MAX_CMDS];
    int ncmds = split_segments(args, is_op, n, seg_start, seg_len);
    if (ncmds == 0)
        return;

    char cmdtext[256];
    make_cmdtext(line, bg, cmdtext, sizeof cmdtext);

    if (ncmds == 1 && !bg && !is_op[0] && is_builtin(args[0]))
        run_builtin_redirected(args, is_op, n);           /* cd, jobs, fg ... in the shell */
    else
        run_pipeline(args, is_op, seg_start, seg_len, ncmds, bg, cmdtext);
}

/* ---------- signals and start-up ---------- */

static void on_sigint(int sig)
{
    (void)sig;
    write(STDOUT_FILENO, "\n", 1);
}

static void init_shell(void)
{
    struct sigaction sa;

    shell_pid = getpid();
    interactive = isatty(STDIN_FILENO);

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;                        /* no SA_RESTART: getline gets EINTR */
    sigaction(SIGINT, &sa, NULL);

    if (interactive) {
        /* wait until we are in the foreground, then own the terminal */
        while (tcgetpgrp(STDIN_FILENO) != (shell_pgid = getpgrp()))
            kill(-shell_pgid, SIGTTIN);
        signal(SIGTSTP, SIG_IGN);           /* Ctrl+Z must not stop the shell */
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);
        setpgid(0, 0);
        shell_pgid = getpgrp();
        tcsetpgrp(STDIN_FILENO, shell_pgid);
    } else {
        shell_pgid = getpgrp();
    }
}

/* ---------- main loop ---------- */

int main(void)
{
    char *line = NULL;
    size_t cap = 0;
    char *args[MAX_ARGS];
    int is_op[MAX_ARGS];

    init_shell();

    for (;;) {
        reap_jobs();                        /* report finished background jobs */

        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof cwd) == NULL)
            strcpy(cwd, "?");
        printf("minishell:%s$ ", cwd);
        fflush(stdout);

        if (getline(&line, &cap, stdin) == -1) {
            if (errno == EINTR) {           /* Ctrl+C at the prompt */
                clearerr(stdin);
                errno = 0;
                continue;
            }
            printf("\n");                   /* Ctrl+D */
            break;
        }

        add_history(line);

        char *buf = malloc(2 * strlen(line) + 2);
        int n = parse_line(line, buf, args, is_op);
        if (n > 0)
            execute_line(line, args, is_op, n);
        free(buf);
    }
    shutdown_shell();
    free(line);
    return 0;
}
