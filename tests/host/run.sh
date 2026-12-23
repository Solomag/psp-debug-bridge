#!/bin/sh
# guard.c and filecmds.c checked on the PC (Linux or WSL, gcc)
cd "$(dirname "$0")" || exit 1
out=$(mktemp -d) || exit 1
gcc -std=gnu11 -D_GNU_SOURCE -g -Wall -Wextra -Wno-pointer-to-int-cast -fsanitize=address,undefined -Istub -o "$out/t" test_host.c && "$out/t"
r=$?
rm -rf "$out"
exit $r
