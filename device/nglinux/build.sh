#!/bin/bash
# Builds image.bin for ngboot: build.sh KERNEL-TREE OUT-DIR, on Linux with
# clang, lld and the LLVM tools (LLVM=1). The tree is a plain Linux 6.18; the
# N-Gage's files are copied into it and a few lines changed (tools/edit.py).
set -e
# Not the names of whoever builds it
export KBUILD_BUILD_USER=ngage KBUILD_BUILD_HOST=ngage-emu
here=$(cd "$(dirname "$0")" && pwd)
tree=$(cd "$1" && pwd)
mkdir -p "$2"; out=$(cd "$2" && pwd)
command -v bc > /dev/null || { mkdir -p "$out/bin"; tr -d '\r' < "$here/tools/bc" > "$out/bin/bc"; chmod +x "$out/bin/bc"; PATH=$PATH:$out/bin; }
(cd "$here/overlay" && find . -type f) | while read -r f; do
	mkdir -p "$tree/$(dirname "$f")"
	tr -d '\r' < "$here/overlay/$f" > "$out/new"
	cmp -s "$out/new" "$tree/$f" || cp "$out/new" "$tree/$f"
done
python3 "$here/tools/edit.py" "$tree"
mk() { make -C "$tree" O="$out/k" ARCH=arm LLVM=1 -s -j"$(nproc)" "$@"; }

clang --target=arm-linux-gnueabi -march=armv4t -marm -mfloat-abi=soft -Os -static -nostdlib -ffreestanding -fno-stack-protector \
	-fno-unwind-tables -fno-asynchronous-unwind-tables -fuse-ld=lld -I"$tree/tools/include/nolibc" -I"$out/uapi/include" \
	-o "$out/init" "$here/init/init.c" 2> "$out/init.log" || {
	mk headers_install INSTALL_HDR_PATH="$out/uapi"
	clang --target=arm-linux-gnueabi -march=armv4t -marm -mfloat-abi=soft -Os -static -nostdlib -ffreestanding -fno-stack-protector \
		-fno-unwind-tables -fno-asynchronous-unwind-tables -fuse-ld=lld -I"$tree/tools/include/nolibc" -I"$out/uapi/include" \
		-o "$out/init" "$here/init/init.c"
}
cat > "$out/initramfs.list" <<EOF
dir /dev 755 0 0
dir /proc 755 0 0
dir /sys 755 0 0
nod /dev/console 600 0 0 c 5 1
file /init $out/init 755 0 0
EOF
{ tr -d '\r' < "$here/ngage.config"; echo "CONFIG_INITRAMFS_SOURCE=\"$out/initramfs.list\""; } > "$out/fragment"
if ! cmp -s "$out/fragment" "$out/fragment.used"; then
	mk KCONFIG_ALLCONFIG="$out/fragment" allnoconfig
	cp "$out/fragment" "$out/fragment.used"
fi
mk zImage nokia/ngage-nem4.dtb
cat "$out/k/arch/arm/boot/zImage" "$out/k/arch/arm/boot/dts/nokia/ngage-nem4.dtb" > "$out/image.bin"
ls -l "$out/image.bin"
