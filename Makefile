CC = gcc
CFLAGS = -Wall -Wextra -g

minishell: src/shell.c
	$(CC) $(CFLAGS) -o minishell src/shell.c

test: minishell
	./tests/run_tests.sh

clean:
	rm -f minishell

.PHONY: test clean
