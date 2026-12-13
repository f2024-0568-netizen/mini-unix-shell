#!/bin/bash
# Runs each test command in real bash and in minishell, then compares the output.
# Usage: from the project root, run:  make test

SHELL_BIN="$(cd "$(dirname "$0")/.." && pwd)/minishell"
WORK=$(mktemp -d)
cd "$WORK" || exit 1
printf 'banana\napple\ncherry\n' > fruits.txt

pass=0; fail=0

# strip the minishell prompt so only command output is compared
clean() { sed -E 's/minishell:[^$]*\$ //g' ; }

check() {
    local name="$1"; local cmd="$2"
    local expected actual
    expected=$(printf '%s\n' "$cmd" | bash 2>&1)
    actual=$(printf '%s\nexit\n' "$cmd" | timeout 10 "$SHELL_BIN" 2>&1 | clean)
    # drop the trailing empty line the prompt leaves behind
    actual=$(printf '%s' "$actual" | sed -e :a -e '/^\n*$/{$d;N;ba' -e '}')
    if [ "$expected" == "$actual" ]; then
        echo "PASS  $name"; pass=$((pass+1))
    else
        echo "FAIL  $name"; echo "  expected: $expected"; echo "  actual:   $actual"
        fail=$((fail+1))
    fi
}

# check_has NAME COMMAND TEXT: passes if minishell output contains TEXT
check_has() {
    local name="$1"; local cmd="$2"; local text="$3"
    local actual
    actual=$(printf '%s\nexit\n' "$cmd" | timeout 10 "$SHELL_BIN" 2>&1 | clean)
    if printf '%s' "$actual" | grep -qF -- "$text"; then
        echo "PASS  $name"; pass=$((pass+1))
    else
        echo "FAIL  $name"; echo "  wanted text: $text"; echo "  actual:      $actual"
        fail=$((fail+1))
    fi
}

# --- basic commands ---
check "echo"                 'echo hello world'
check "ls via PATH"          'ls fruits.txt'
check "pwd built-in"         'pwd'
check "cd then pwd"          'cd /tmp
pwd'
check_has "unknown command"  'nosuchcmd' 'command not found'

# --- quotes ---
check "double quotes"        'echo "a   b"'
check "single quotes"        "echo 'x  y'"
check "backslash space"      'echo a\ b'

# --- redirection ---
check "output >"             'echo hi > out.txt
cat out.txt'
check "append >>"            'echo one > o.txt
echo two >> o.txt
cat o.txt'
check "input <"              'sort < fruits.txt'
check "in and out"           'sort < fruits.txt > sorted.txt
cat sorted.txt'
check "no spaces"            'echo hi>nospace.txt
cat nospace.txt'
check "quoted operator"      'echo "a > b"'
check "built-in redirect"    'pwd > p.txt
cat p.txt'

# --- pipes ---
check "one pipe"             'cat fruits.txt | sort'
check "three commands"       'cat fruits.txt | sort | head -2'
check "pipe and redirect"    'cat fruits.txt | sort > s2.txt
cat s2.txt'
check "quoted pipe"          'echo "a|b"'
check "grep pipe wc"         'cat fruits.txt | grep an | wc -l'

# --- background jobs ---
check_has "background starts" 'sleep 0.2 &' '[1]'
check_has "background done"   'sleep 0.2 &
sleep 0.6
echo after' 'Done  sleep 0.2'
check_has "syntax error"      'ls | | wc' 'syntax error'

cd /; rm -rf "$WORK"
echo
echo "Passed: $pass   Failed: $fail"
[ "$fail" -eq 0 ]
