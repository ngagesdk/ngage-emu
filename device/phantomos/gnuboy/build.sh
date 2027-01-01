#!/bin/bash
# Builds gnuboy for the N-Gage: build.sh GNUBOY CC FONTS OUT RESULT [TEST], on Linux with
# clang, lld and the LLVM tools. GNUBOY is the unpacked source, CC the compiler with musl
# that busybox/build.sh makes, FONTS the folder with ngfonts.h (OUT-DIR of PhantomOS's
# build.sh). phantomos.py --busybox does this. TEST gets a program that compares the ARM
# code with gnuboy's own C.
set -e
here=${PHANTOMOS_GNUBOY:-$(cd "$(dirname "$0")" && pwd)}
src=$1 cc=$2 fonts=$3 out=$4 result=$5 test=$6
rm -rf "$out"
mkdir -p "$out/src"
cp -r "$src"/*.c "$src"/*.h "$src/xz" "$out/src"
for f in "$here"/*.[chS]; do tr -d '\r' < "$f" > "$out/src/$(basename "$f")"; done
cd "$out/src"
# lcd.S has this one, too, but gnuboy has no switch for it
sed -i 's/^void bg_scan()$/void bg_scan_c()/' lcd.c
grep -q '^void bg_scan_c()' lcd.c
# and test.c has to put these back between two runs
sed -i 's/^static byte \*vdest;/byte *vdest;\nint window_line;/; s/^\tstatic int WL = 0;//; s/\bWL\b/window_line/g' lcd.c

# sgb.c listens to P1, and answers there
sed -i 's/^void pad_refresh()$/void pad_refresh_dmg()/' hw.c
grep -q '^void pad_refresh_dmg()' hw.c
sed -i 's/^\t\tpad_refresh();/\t\tsgb_write(b);\n&/; s/^#include "hw.h"/&\n#include "sgb.h"/' mem.c
grep -q 'sgb_write' mem.c && grep -q 'sgb.h' mem.c

# cable.c has the serial port
sed -i '/FIXME - this is a hack for stupid roms/,/R_SC = b;/c\\t\tcable_control(b);' mem.c
sed -i 's/^\t\tR_SC &= 0x7f;/\t\tif (!cable_linked()) R_SC \&= 0x7f;/; s/^#include "hw.h"/&\n#include "cable.h"/' mem.c
grep -q 'cable_control' mem.c && grep -q 'cable_linked' mem.c && grep -q 'cable.h' mem.c

flags="-O2 -ffunction-sections -fdata-sections -fno-strict-aliasing -DIS_LITTLE_ENDIAN -I. -I$fonts"
objects=()
compile() { # FILE FLAGS...
	local f=$1; shift
	"$cc" $flags "$@" -c "$f" -o "${f//\//_}.o" &
	objects+=("${f//\//_}.o")
}
for f in emu hw lcdc loader mem palette rtc save sound inflate miniz_tinfl \
	xz/xz_crc32 xz/xz_crc64 xz/xz_dec_lzma2 xz/xz_dec_stream xz/xz_dec_bcj; do
	compile $f.c -w
done
compile lcd.c -w -DUSE_ASM
compile cpu.c -w -Dcpu_emulate=cpu_emulate_c # for what cpu.S leaves to it
compile arm.c -Wall -Wextra -Wno-unused-function -Wno-deprecated-non-prototype -Wno-strict-prototypes
compile sgb.c -Wall -Wextra -Wno-deprecated-non-prototype -Wno-strict-prototypes
compile cpu.S
compile lcd.S
core=("${objects[@]}")
compile cable.c -Wall -Wextra -Wno-deprecated-non-prototype -Wno-strict-prototypes
compile ngage.c -Wall -Wextra -Wno-deprecated-non-prototype
wait
for f in "${objects[@]}"; do [ -s "$f" ]; done
"$cc" -Wl,--gc-sections -o gnuboy.elf "${objects[@]}"
# Each handler in cpu.S has 64 bytes
llvm-nm gnuboy.elf | python3 -c "
import sys
a = {n: int(v, 16) for v, t, n in (l.split() for l in sys.stdin if l[0] != ' ')}
sys.exit(a['cpu_table_end'] - a['cpu_table'] != 16384 and 'cpu.S: a handler is too long or missing: %d' % (a['cpu_table_end'] - a['cpu_table']))"
llvm-strip gnuboy.elf
cp gnuboy.elf "$result"
if [ -n "$test" ]; then
	"$cc" $flags -Wall -Wextra -Wno-deprecated-non-prototype -Wno-unused-function -c test.c -o test.o
	"$cc" -Wl,--gc-sections -o "$test" "${core[@]}" test.o
fi
