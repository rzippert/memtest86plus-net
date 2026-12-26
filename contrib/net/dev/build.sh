#!/bin/sh
# Build every supported architecture we can, in parallel. Prints diagnostics only.
cd "$(dirname "$0")/../../.." || exit 1
run() { docker run --rm -u "$(id -u):$(id -g)" -v "$PWD":/src -w "/src/build/$1" "$2" make -s -j6 $3 mt86plus 2>&1 \
        | grep -E '(warning|error|undefined|\*\*\*)' | grep -v GNU-stack; ls -l "build/$1/mt86plus"; }
run x86_64  mt86net-dev & run i586 mt86net-dev &
run aarch64 mt86net-arm "CC=aarch64-linux-gnu-gcc LD=aarch64-linux-gnu-ld OBJCOPY=aarch64-linux-gnu-objcopy" &
wait
