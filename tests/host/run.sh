#!/bin/sh
# guard.c, filecmds.c and the screenshot code checked on the PC (Linux or WSL, gcc)
cd "$(dirname "$0")" || exit 1
out=$(mktemp -d) || exit 1
gcc -std=gnu11 -D_GNU_SOURCE -g -Wall -Wextra -Wno-pointer-to-int-cast -fsanitize=address,undefined -Istub -o "$out/t" test_host.c && "$out/t" &&
    # the screenshot code of the kernel module, against pspdb's picture of the screen
    sed -n '/^#define SHOT_W/,/^\/\* zlib/p' ../../plugin/kernel/main.c > "$out/shot_code.inc" &&
    gcc -std=gnu11 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -I"$out" -o "$out/s" test_shot.c &&
    python3 -I -X utf8 test_delta.py "$out/s"
r=$?
rm -rf "$out"
exit $r
