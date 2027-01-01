#!/bin/bash
# Builds Nano-Java for the N-Gage: build.sh SOURCE CC FONTS OUT RESULT JDK, on Linux with
# clang, lld and the LLVM tools. SOURCE is the unpacked source, CC the compiler with musl
# that busybox/build.sh makes, FONTS the folder with ngfonts.h (OUT-DIR of PhantomOS's
# build.sh), JDK a Java Development Kit 8: later ones do not write classes for phones.
# phantomos.py --busybox does this.
set -e
here=${PHANTOMOS_NANOJAVA:-$(cd "$(dirname "$0")" && pwd)}
src=$1 cc=$2 fonts=$3 out=$4 result=$5 jdk=$6
rm -rf "$out"
mkdir -p "$out/nano" "$out/classes"
cp -r "$src/src" "$src/classlib" "$out/nano"
for f in "$here"/*.[chS]; do tr -d '\r' < "$f" > "$out/nano/$(basename "$f")"; done
cd "$out/nano"

# The card can be written only meanwhile, and a file takes the place of the old one at once
sed -i 's/^        remove(path);$//; s/^static const NativeEntry storage_natives\[\] = {$/void ng_writable(int on);\
static int write_it(Thread *t, Slot *args, Slot *ret)\
{\
    ng_writable(1);\
    int r = Storage_write(t, args, ret);\
    ng_writable(0);\
    return r;\
}\
static int delete_it(Thread *t, Slot *args, Slot *ret)\
{\
    ng_writable(1);\
    int r = Storage_delete(t, args, ret);\
    ng_writable(0);\
    return r;\
}\
&/; s/\(storage_natives.*\|"write", NULL, \)Storage_write}/\1write_it}/; s/"delete", NULL, Storage_delete}/"delete", NULL, delete_it}/' src/midp/natives_storage.c
[ "$(grep -c 'NULL, write_it}\|NULL, delete_it}' src/midp/natives_storage.c)" = 2 ]
! grep -q '^        remove(path);' src/midp/natives_storage.c
# Class.newInstance: games have classes that are not public, and make them of their own
# package. That is allowed, and nothing here looks whether it is the same one.
sed -i 's/if (!(init->access & ACC_PUBLIC) || !(c->access & ACC_PUBLIC))/if (init->access \& ACC_PRIVATE)/' src/vm/natives_lang.c
grep -q 'if (init->access & ACC_PRIVATE)' src/vm/natives_lang.c

find classlib/src -name '*.java' | LC_ALL=C sort > files
"$jdk/bin/javac" -nowarn -Xlint:-options -encoding UTF-8 -source 1.3 -target 1.3 -bootclasspath "$out/classes" -extdirs "" -d "$out/classes" @files
# The same file each time
(cd "$out/classes" && find . -type f -exec touch -d 2026-10-09T00:00Z {} + && find . -type f | sed 's/^..//' | LC_ALL=C sort > ../names && TZ=UTC "$jdk/bin/jar" cfM "$out/nano/classlib.jar" @../names)

flags="-O2 -ffunction-sections -fdata-sections -fno-strict-aliasing -std=gnu99 -I. -I$fonts"
objects=()
compile() { # FILE FLAGS...
	local f=$1; shift
	"$cc" $flags "$@" -c "$f" -o "${f//\//_}.o" &
	objects+=("${f//\//_}.o")
}
for f in src/vm/*.c src/util/*.c src/midp/*.c src/audio/*.c; do
	compile "$f" -w
done
compile ngage.c -Wall -Wextra
compile lib.S
wait
for f in "${objects[@]}"; do [ -s "$f" ]; done
"$cc" -Wl,--gc-sections -o nanojava.elf "${objects[@]}"
llvm-strip -o "$result" nanojava.elf
