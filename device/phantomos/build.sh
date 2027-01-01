#!/bin/bash
# Builds image.bin for ngboot, and qd.bin for an N-Gage QD: build.sh KERNEL-TREE OUT-DIR [FILES-DIR], on
# Linux with clang, lld and the LLVM tools (LLVM=1). phantomos.py does this and
# the rest. The tree is a plain Linux 6.18; the N-Gage's files are copied into
# it and a few lines changed (tools/edit.py). Only what changed is built again.
# What is in FILES-DIR goes into the system as it is. PHANTOMOS_CONFIG can hold
# more lines for the kernel's configuration.
set -e
# Not the names of whoever builds it
export KBUILD_BUILD_USER=ngage KBUILD_BUILD_HOST=ngage-emu
here=$(cd "$(dirname "$0")" && pwd)
tree=$(cd "$1" && pwd)
mkdir -p "$2"; out=$(cd "$2" && pwd)
files=${3:+$(cd "$3" && pwd)}
command -v bc > /dev/null || { mkdir -p "$out/bin"; tr -d '\r' < "$here/tools/bc" > "$out/bin/bc"; chmod +x "$out/bin/bc"; PATH=$PATH:$out/bin; }
(cd "$here/overlay" && find . -type f) | while read -r f; do
	mkdir -p "$tree/$(dirname "$f")"
	tr -d '\r' < "$here/overlay/$f" > "$out/new"
	cmp -s "$out/new" "$tree/$f" || cp "$out/new" "$tree/$f"
done
python3 "$here/tools/edit.py" "$tree"
mk() { make -C "$tree" O="$out/k" ARCH=arm LLVM=1 -s -j"${JOBS:-$(nproc)}" "$@"; }

{ tr -d '\r' < "$here/ngage.config"; echo "CONFIG_INITRAMFS_SOURCE=\"$out/initramfs.list\""; echo "$PHANTOMOS_CONFIG"
	# which can change what there is to configure. Without the second an old folder takes
	# the default of a new option, and a new folder, as CI has, leaves the option out.
	echo "# edit.py $(tr -d '\r' < "$here/tools/edit.py" | cksum)"
	echo "# Kconfig $(tr -d '\r' < "$here/overlay/arch/arm/mach-ngage/Kconfig" | cksum)"; } > "$out/fragment"
if ! cmp -s "$out/fragment" "$out/fragment.used"; then
	mk KCONFIG_ALLCONFIG="$out/fragment" allnoconfig
	cp "$out/fragment" "$out/fragment.used"
fi
# The kernel's headers for programs, not the computer's own
mk headers
python3 "$here/tools/fonts.py" "$tree" > "$out/ngfonts.h"
python3 "$here/tools/icons.py" "$here/ui/icons" > "$out/ngicons.h"
# What *#0000# and System show: the project's version, the commit and its day, if git
# knows them. ".dev" is a build with changes that are not committed.
here_git() { git -c safe.directory='*' -C "$here" "$@" 2> /dev/null || true; }
commit=$(here_git log -1 --format=%H | cut -c1-7)
[ -z "$commit" ] || commit="+$commit$(here_git status --porcelain -uno -- . ../../src ../../CMakeLists.txt | sed -n '1s/.*/.dev/p')"
{
	echo "#define PHANTOMOS_VERSION \"$(sed -n 's/^project(ngage-emu VERSION \([0-9.]*\).*/\1/p' "$here/../../CMakeLists.txt")$commit\""
	echo "#define PHANTOMOS_DATE \"$(here_git log -1 --format=%cs)\""
} > "$out/ngversion.h"
tr -d '\r' < "$here/prog.sh" > "$out/prog.sh"
prog() { PHANTOMOS=$here bash "$out/prog.sh" "$tree" "$out" "$1" "$2"; } # source, result
rm -rf "${out:?}/root"
mkdir -p "$out/root/bin" "$out/root/apps"
prog "$here/ui/init.c" "$out/root/init"
prog "$here/ui/ui.c" "$out/root/bin/ui"
prog "$here/ui/link.c" "$out/root/bin/link"
prog "$here/ui/patch.c" "$out/root/bin/patch"
prog "$here/symbian/epoc.c" "$out/root/bin/epoc"
for f in "$here"/apps/*.c; do [ -e "$f" ] || continue; prog "$f" "$out/root/apps/$(basename "$f" .c)"; done
{
	echo "dir /dev 755 0 0"
	echo "dir /proc 755 0 0"
	echo "dir /sys 755 0 0"
	echo "nod /dev/console 600 0 0 c 5 1"
	for r in "$out/root" ${files:+"$files"}; do
		(cd "$r" && find . -mindepth 1 | LC_ALL=C sort) | while read -r f; do
			case $f in *[[:space:]]*) echo "$f: no spaces in names, please" >&2; exit 1;; esac
			if [ -d "$r/$f" ]; then
				echo "dir ${f#.} 755 0 0"
			else # a Windows disk shows all files as executable: go by the content
				mode=644
				[ "$(head -c 4 "$r/$f" | tail -c 3)" = ELF ] && mode=755
				[ "$(head -c 2 "$r/$f" | tr -d '\0')" = '#!' ] && mode=755
				echo "file ${f#.} $r/$f $mode 0 0"
			fi
		done
	done
} > "$out/initramfs.list"
# Packed with ui/pack.h and not with gzip, so that a phone can do the same after an
# update that has only what is different (ui/delta.h)
clang -O2 -Wall -Wextra -o "$out/ngpatch.new" "$here/tools/patch.c"
if ! cmp -s "$out/ngpatch.new" "$out/ngpatch"; then
	cp "$out/ngpatch.new" "$out/ngpatch"
	rm -f "$out/k/arch/arm/boot/compressed/piggy_data"
fi
mk KGZIP="$out/ngpatch" zImage nokia/ngage-nem4.dtb nokia/ngage-rh29.dtb
cat "$out/k/arch/arm/boot/zImage" "$out/k/arch/arm/boot/dts/nokia/ngage-nem4.dtb" > "$out/image.bin"
# The same kernel for the QD, but not with ENOS, which is the NEM-4's
rm -f "$out/qd.bin"
if ! grep -q '^CONFIG_NGAGE_ENOS=y' "$out/fragment"; then
	cat "$out/k/arch/arm/boot/zImage" "$out/k/arch/arm/boot/dts/nokia/ngage-rh29.dtb" > "$out/qd.bin"
fi
