/*
 * Mini Unix Shell - Step 1
 * Features: prompt, read line, split into words, run external commands
 * (fork + execvp + waitpid), built-ins: cd, pwd, help, exit.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <errno.h>
#include <limits.h>

#define MAX_ARGS 64

/* Split a line into words (separated by spaces/tabs). Returns word count. */
static int parse_line(char *line, char **args)
{
    int n = 0;
    char *tok = strtok(line, " \t\r\n");
    while (tok != NULL && n < MAX_ARGS - 1) {
        args[n++] = tok;
        tok = strtok(NULL, " \t\r\n");
    }
    args[n] = NULL;
    return n;
}

/* Built-in commands. Returns 1 if the command was a built-in, else 0. */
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
    if (strcmp(args[0], "help") == 0) {
        printf("Mini shell built-ins: cd [dir], pwd, help, exit\n"
               "Any other command is run as an external program.\n");
        return 1;
    }
    return 0;
}

/* Run an external command in a child process and wait for it. */
static void run_external(char **args)
{
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return;
    }
    if (pid == 0) {                 /* child */
        execvp(args[0], args);
        fprintf(stderr, "%s: command not found\n", args[0]);
        _exit(127);
    }
    int status;                     /* parent */
    waitpid(pid, &status, 0);
}

int main(void)
{
    char *line = NULL;
    size_t cap = 0;
    char *args[MAX_ARGS];

    for (;;) {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof cwd) == NULL)
            strcpy(cwd, "?");
        printf("minishell:%s$ ", cwd);
        fflush(stdout);

        if (getline(&line, &cap, stdin) == -1) {   /* Ctrl+D */
            printf("\n");
            break;
        }
        if (parse_line(line, args) == 0)
            continue;                              /* empty line */
        if (!run_builtin(args))
            run_external(args);
    }
    free(line);
    return 0;
}
