/*
 * Mini Unix Shell - Step 4
 * Adds: pipes  cmd1 | cmd2 | cmd3  (together with redirection)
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

static char *history[MAX_HISTORY];
static int history_count = 0;

/* ---------- history ---------- */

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

/* ---------- parser ---------- */

static int is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/*
 * Split a line into words. Results are written into buf (which must be at
 * least 2*strlen(line)+2 bytes); args[] points into buf.
 *  - words are separated by spaces/tabs
 *  - "double quotes" and 'single quotes' keep spaces inside one word
 *  - backslash escapes the next character (outside single quotes)
 *  - unquoted <  >  >>  |  become operator tokens (is_op[i] = 1), even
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

        if (*r == '<' || *r == '>' || *r == '|') {  /* operator token */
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
                else if (is_space(*r) || *r == '<' || *r == '>' || *r == '|') break;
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
    return strcmp(name, "exit") == 0 || strcmp(name, "cd") == 0 ||
           strcmp(name, "pwd") == 0  || strcmp(name, "history") == 0 ||
           strcmp(name, "help") == 0;
}

static void run_builtin(char **args)
{
    if (strcmp(args[0], "exit") == 0) {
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
    } else if (strcmp(args[0], "help") == 0) {
        printf("Mini shell built-ins: cd [dir], pwd, history, help, exit\n"
               "Quotes: echo \"hello   world\"\n"
               "Redirection: cmd > file, cmd >> file, cmd < file\n"
               "Pipes: cmd1 | cmd2 | cmd3\n"
               "Ctrl+C stops the running command, Ctrl+D exits the shell.\n");
    }
}

/* Run a built-in with redirection applied, then restore stdin/stdout. */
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

/* ---------- running external commands ---------- */

static void run_external(char **args, int *is_op, int n)
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return;
    }
    if (pid == 0) {                         /* child */
        signal(SIGINT, SIG_DFL);
        if (apply_redirs(args, is_op, &n) < 0)
            _exit(1);
        if (args[0] == NULL)                /* only redirections, e.g. "> file" */
            _exit(0);
        execvp(args[0], args);
        fprintf(stderr, "%s: command not found\n", args[0]);
        _exit(127);
    }
    int status;                             /* parent */
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT)
        printf("\n");
}

/* ---------- pipelines ---------- */

#define MAX_CMDS (MAX_ARGS / 2 + 1)

/*
 * Run  cmd1 | cmd2 | ... | cmdN.
 * seg_start[k] / seg_len[k] say where command k lives in args[] / is_op[].
 * Every command runs in its own child process; pipes connect the
 * stdout of one child to the stdin of the next. Redirections (< >) are
 * applied after the pipes, so they win over them.
 */
static void run_pipeline(char **args, int *is_op, int *seg_start, int *seg_len, int ncmds)
{
    int fds[MAX_CMDS][2];
    pid_t pids[MAX_CMDS];

    fflush(stdout);
    for (int k = 0; k < ncmds - 1; k++) {
        if (pipe(fds[k]) < 0) {
            perror("pipe");
            for (int j = 0; j < k; j++) { close(fds[j][0]); close(fds[j][1]); }
            return;
        }
    }

    int started = 0;
    for (int k = 0; k < ncmds; k++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            break;
        }
        if (pid == 0) {                                   /* child k */
            signal(SIGINT, SIG_DFL);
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
        pids[started++] = pid;
    }

    for (int j = 0; j < ncmds - 1; j++) {                 /* parent: close all ends */
        close(fds[j][0]);
        close(fds[j][1]);
    }

    int status = 0;
    for (int k = 0; k < started; k++) {
        while (waitpid(pids[k], &status, 0) < 0 && errno == EINTR)
            ;
    }
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT)
        printf("\n");
}

/*
 * Split the token list at '|' tokens and run it.
 * Returns 1 if the line contained a pipe (and was handled), 0 if not.
 */
static int try_pipeline(char **args, int *is_op, int n)
{
    int has_pipe = 0;
    for (int i = 0; i < n; i++)
        if (is_op[i] && args[i][0] == '|')
            has_pipe = 1;
    if (!has_pipe)
        return 0;

    int seg_start[MAX_CMDS], seg_len[MAX_CMDS];
    int ncmds = 0, start = 0;

    for (int i = 0; i <= n; i++) {
        if (i == n || (is_op[i] && args[i][0] == '|')) {
            if (i == start) {                             /* empty command */
                fprintf(stderr, "minishell: syntax error near '|'\n");
                return 1;
            }
            if (ncmds >= MAX_CMDS) {
                fprintf(stderr, "minishell: too many commands in pipeline\n");
                return 1;
            }
            seg_start[ncmds] = start;
            seg_len[ncmds] = i - start;
            ncmds++;
            if (i < n)
                args[i] = NULL;                           /* terminate this command */
            start = i + 1;
        }
    }
    run_pipeline(args, is_op, seg_start, seg_len, ncmds);
    return 1;
}

/* ---------- signals ---------- */

static void on_sigint(int sig)
{
    (void)sig;
    write(STDOUT_FILENO, "\n", 1);
}

static void setup_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
}

/* ---------- main loop ---------- */

int main(void)
{
    char *line = NULL;
    size_t cap = 0;
    char *args[MAX_ARGS];
    int is_op[MAX_ARGS];

    setup_signals();

    for (;;) {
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
        if (n > 0) {
            if (try_pipeline(args, is_op, n))
                ;                           /* pipeline handled */
            else if (!is_op[0] && is_builtin(args[0]))
                run_builtin_redirected(args, is_op, n);
            else
                run_external(args, is_op, n);
        }
        free(buf);
    }
    free(line);
    for (int i = 0; i < history_count; i++)
        free(history[i]);
    return 0;
}
