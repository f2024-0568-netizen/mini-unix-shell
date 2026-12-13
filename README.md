# Mini Unix Shell

A small Unix shell written in C for the Operating Systems course project.
It uses real system calls (`fork`, `execvp`, `waitpid`, `pipe`, `dup2`, `setpgid`, `tcsetpgrp`, `kill`) instead of calling `system()`.

## Build and run

Needs Linux (Ubuntu or WSL) and `gcc`.

```
make
./minishell
```

Run the tests:

```
make test
```

Remove the build:

```
make clean
```

## Features

| Feature | Example |
|---|---|
| Run any program | `ls -l`, `gcc main.c` |
| Built-ins | `cd`, `pwd`, `history`, `jobs`, `fg`, `bg`, `help`, `exit` |
| Quotes and escapes | `echo "hello   world"`, `echo 'a b'`, `echo a\ b` |
| Output redirection | `ls > files.txt`, `ls >> files.txt` |
| Input redirection | `sort < files.txt` |
| Pipes | `cat file.txt \| grep abc \| wc -l` |
| Pipes with redirection | `cat file.txt \| sort > sorted.txt` |
| Background jobs | `sleep 30 &` |
| Job control | `Ctrl+Z` to stop, `bg` to resume in background, `fg` to bring back |
| Signals | `Ctrl+C` stops the running command, the shell stays alive |
| Exit | `exit` or `Ctrl+D` |

## How it works

1. **Read** a line with `getline` and save it in history.
2. **Parse** it into tokens. Quotes keep spaces inside one word. Unquoted `< > >> | &` become operator tokens.
3. **Split** the tokens at `|` into commands and check for a trailing `&`.
4. **Run:**
   - A single built-in without `&` runs inside the shell (so `cd` can change the shell's directory).
   - Everything else runs as a job: one child process per command, all in one process group, connected with pipes. Redirections are applied in each child before `execvp`.
5. **Wait** for a foreground job (the terminal is handed to its process group), or print `[n] pid` for a background job.
6. Before each prompt, finished background jobs are collected with `waitpid(WNOHANG)` so no zombie processes are left.

## Project structure

```
src/shell.c        the whole shell
tests/run_tests.sh compares our shell with bash on 20+ commands
Makefile           build, test, clean
docs/              report and diagrams
```

## Limitations

No wildcards (`*.c`), no `$VAR` expansion, no `&&` / `||` / `;`, no scripting (`if`, `for`), no tab completion, and no `2>` error redirection.
