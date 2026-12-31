#!/bin/sh
# Host tests of the parts without hardware access.
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
run() {
  test=$1
  shift
  "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o "$out/$test" "test_$test.c" "$@" -lm
  "$out/$test"
}
run smemcore smemcore.c
run mdtcore mdtcore.c
run smp2pcore smp2pcore.c smemcore.c
run glinkcore glinkcore.c smemcore.c
run ampcore ampcore.c
run ampsetup ampsetup.c
run afecore afecore.c
run swrcore swrcore.c
run micchip micchip.c swrcore.c
run wavecore wavecore.c
run streamcore streamcore.c
run tunecore tunecore.c
run smmucore smmucore.c
run playcore playcore.c
