CC = gcc
CFLAGS = -Wall -Wextra -g

minishell: src/shell.c
	$(CC) $(CFLAGS) -o minishell src/shell.c

clean:
	rm -f minishell
