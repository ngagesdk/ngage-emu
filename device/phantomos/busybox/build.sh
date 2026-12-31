#!/bin/bash
# Builds BusyBox for the N-Gage, as one program with nothing beside it:
# build.sh BUSYBOX MUSL HEADERS OUT RESULT, on Linux with clang, lld and the LLVM tools.
# BUSYBOX and MUSL are the unpacked sources, HEADERS the kernel's for programs
# (build.sh of PhantomOS leaves them in OUT-DIR/k/usr/include). phantomos.py --busybox does this.
set -e
here=${PHANTOMOS_BUSYBOX:-$(cd "$(dirname "$0")" && pwd)}
bb=$1 musl=$2 headers=$3 out=$4 result=$5
jobs=${JOBS:-$(nproc)}
export SOURCE_DATE_EPOCH=1727395200 # the day of its source, so that it is the same each time
mkdir -p "$out/musl" "$out/bb"
out=$(cd "$out" && pwd) bb=$(cd "$bb" && pwd) musl=$(cd "$musl" && pwd) headers=$(cd "$headers" && pwd)
target="clang --target=armv4t-linux-musleabi -march=armv4t -marm -mfloat-abi=soft -fuse-ld=lld -Qunused-arguments"
sys=$out/sys

if [ ! -f "$sys/lib/librt4t.a" ] || [ "$here/rt.c" -nt "$sys/lib/librt4t.a" ]; then
	(cd "$out/musl" && CC="$target" AR=llvm-ar RANLIB=llvm-ranlib LIBCC=" " CFLAGS="-Os -ffunction-sections -fdata-sections" \
		"$musl/configure" --prefix="$sys" --target=arm-linux-musleabi --disable-shared > configure.log
	make -s -j"$jobs" install > make.log 2>&1 || { tail -30 make.log; exit 1; })
	tr -d '\r' < "$here/rt.c" > "$out/rt.c"
	$target -Os -Wall -Wextra -ffreestanding -fno-builtin -c "$out/rt.c" -o "$out/rt.o"
	llvm-ar rcs "$sys/lib/librt4t.a" "$out/rt.o"
fi

# A compiler that knows where that library is
cat > "$out/cc" <<EOT
#!/bin/bash
link=1
for a in "\$@"; do case \$a in -c|-S|-E|-M|-MM|-r) link=;; esac; done
base="$target -nostdinc -isystem $sys/include -isystem $headers -isystem \$(clang -print-resource-dir)/include"
[ \$link ] || exec \$base "\$@"
exec \$base -nostdlib -static $sys/lib/crt1.o "\$@" -L$sys/lib -Wl,--start-group -lc -lrt4t -Wl,--end-group
EOT
chmod +x "$out/cc"

tr -d '\r' < "$here/config" > "$out/config"
if ! cmp -s "$out/config" "$out/config.used"; then
	# Nothing but what is in there; its configuration program would ignore that file
	{
		make -s -C "$bb" O="$out/bb" allnoconfig
		names=$(sed -n 's/^\(CONFIG_[A-Z0-9_]*\)=.*/\1/p' "$out/config" | paste -sd '|')
		grep -v -E "^(# )?($names)( is not set|=)" "$out/bb/.config" > "$out/bb/.config.new"
		cat "$out/config" >> "$out/bb/.config.new"
		mv "$out/bb/.config.new" "$out/bb/.config"
		(yes n || true) | make -s -C "$out/bb" oldconfig
	} > "$out/config.log" 2>&1 || { tail -20 "$out/config.log"; exit 1; }
	grep '^CONFIG_' "$out/config" | while read -r n; do grep -qxF -- "$n" "$out/bb/.config" || echo "BusyBox does not know $n"; done
	cp "$out/config" "$out/config.used"
fi
make -s -C "$out/bb" CC="$out/cc" HOSTCC=gcc AR=llvm-ar NM=llvm-nm STRIP=llvm-strip OBJCOPY=llvm-objcopy OBJDUMP=llvm-objdump \
	SKIP_STRIP=n -j"$jobs" busybox > "$out/make.log" 2>&1 || { grep -m20 -A5 "error:" "$out/make.log" || tail -30 "$out/make.log"; exit 1; }
cp "$out/bb/busybox" "$result"
