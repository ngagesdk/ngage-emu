#!/bin/bash
# Builds one program for the N-Gage's Linux: prog.sh TREE OUT-DIR SOURCE RESULT,
# after build.sh has run once for that OUT-DIR. $PHANTOMOS is this folder.
set -e
shopt -s nullglob
more=("$(dirname "$3")"/*.S) # what goes with it in ARM code
clang --target=arm-linux-gnueabi -march=armv4t -marm -mfloat-abi=soft -Os -static -nostdlib -ffreestanding \
	-Wall -Wextra -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -fuse-ld=lld -Wl,-s \
	-nostdlibinc -I"$1/tools/include/nolibc" -isystem "$2/k/usr/include" -I"$2" -I"$PHANTOMOS/ui" -I"$PHANTOMOS/../../src/core" -o "$4" "$3" "${more[@]}"
