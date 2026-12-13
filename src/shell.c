/*
 * Mini Unix Shell - Step 2
 * Adds: quote-aware parser ("..." '...' and backslash), history,
 * Ctrl+C handling (shell survives, running command is stopped).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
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
    /* strip trailing newline/spaces */
    char *copy = strdup(line);
    size_t len = strlen(copy);
    while (len > 0 && (copy[len - 1] == '\n' || copy[len - 1] == '\r' || copy[len - 1] == ' '))
        copy[--len] = '\0';
    if (len == 0) { free(copy); return; }

    if (history_count == MAX_HISTORY) {          /* drop oldest */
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

/*
 * Split a line into words, in place.
 *  - words are separated by spaces/tabs
 *  - "double quotes" and 'single quotes' keep spaces inside one word
 *  - backslash escapes the next character (outside single quotes)
 * Returns the number of words, or -1 if a quote is not closed.
 */
static int parse_line(char *line, char **args)
{
    int n = 0;
    char *r = line;     /* read pointer  */
    char *w = line;     /* write pointer */

    while (*r) {
        while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r')
            r++;
        if (*r == '\0')
            break;
        if (n >= MAX_ARGS - 1) {
            fprintf(stderr, "minishell: too many arguments\n");
            break;
        }

        args[n++] = w;
        char quote = 0;
        while (*r) {
            if (quote) {
                if (*r == quote) { quote = 0; r++; }
                else if (quote == '"' && *r == '\\' && r[1]) { r++; *w++ = *r++; }
                else *w++ = *r++;
            } else {
                if (*r == '"' || *r == '\'') { quote = *r; r++; }
                else if (*r == '\\' && r[1]) { r++; *w++ = *r++; }
                else if (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r') break;
                else *w++ = *r++;
            }
        }
        if (quote) {
            fprintf(stderr, "minishell: unclosed quote\n");
            return -1;
        }
        if (*r) r++;            /* skip the separator */
        *w++ = '\0';
    }
    args[n] = NULL;
    return n;
}

/* ---------- built-ins ---------- */

static int run_builtin(char **args)
{
    if (strcmp(args[0], "exit") == 0) {
        exit(0);
    }
    if (strcmp(args[0], "cd") == 0) {
        const char *dir = args[1] ? args[1] : getenv("HOME");
        if (dir == NULL || chdir(dir) != 0)
            fprintf(stderr, "cd: %s: %s\n", dir ? dir : "(no HOME)", strerror(errno));
        return 1;
    }
    if (strcmp(args[0], "pwd") == 0) {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof cwd))
            printf("%s\n", cwd);
        else
            perror("pwd");
        return 1;
    }
    if (strcmp(args[0], "history") == 0) {
        print_history();
        return 1;
    }
    if (strcmp(args[0], "help") == 0) {
        printf("Mini shell built-ins: cd [dir], pwd, history, help, exit\n"
               "Quotes are supported: echo \"hello   world\"\n"
               "Ctrl+C stops the running command, Ctrl+D exits the shell.\n");
        return 1;
    }
    return 0;
}

/* ---------- running commands ---------- */

static void run_external(char **args)
{
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return;
    }
    if (pid == 0) {                         /* child */
        signal(SIGINT, SIG_DFL);            /* Ctrl+C must kill the child */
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

/* ---------- signals ---------- */

static void on_sigint(int sig)
{
    (void)sig;
    /* Only print a newline; the main loop shows a fresh prompt. */
    write(STDOUT_FILENO, "\n", 1);
}

static void setup_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;                        /* no SA_RESTART: getline gets EINTR */
    sigaction(SIGINT, &sa, NULL);
}

/* ---------- main loop ---------- */

int main(void)
{
    char *line = NULL;
    size_t cap = 0;
    char *args[MAX_ARGS];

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

        int n = parse_line(line, args);
        if (n <= 0)
            continue;                       /* empty line or parse error */
        if (!run_builtin(args))
            run_external(args);
    }
    free(line);
    for (int i = 0; i < history_count; i++)
        free(history[i]);
    return 0;
}
