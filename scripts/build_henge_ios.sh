#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HENGE="$ROOT/third_party/henge"

# 1. Build libhengerestore.a (libplist, libimobiledevice, libirecovery, usbmuxd, idevicerestore, libzip, install.c)
zsh "$HENGE/tools/build_ios_restore.sh"

# 2. Build libhengevm.a (core/, devices/, host/, ios/Native/henge-vm.c + henge-ios-jit.c + henge-brk.S)
SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CC=(xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=17.0 -isysroot "$SDK")
COMPAT=(-I"$HENGE/ios/compat/include")
CFLAGS=(-std=c11 -Wall -Wextra -Wno-unused-parameter -O3 -g
        -I"$HENGE/core" -I"$HENGE/host" -I"$HENGE/devices" -I"$HENGE/ios/Native"
        "${COMPAT[@]}")

OB="$HENGE/build/ios/vm"
mkdir -p "$OB/core" "$OB/devices" "$OB/host" "$OB/native"

OBJS=()

for f in "$HENGE"/core/*.c; do
    base="$(basename "${f%.c}")"
    obj="$OB/core/${base}.o"
    if [ "$base" = "mmu" ]; then
        "${CC[@]}" "${CFLAGS[@]}" -mgeneral-regs-only -c "$f" -o "$obj"
    else
        "${CC[@]}" "${CFLAGS[@]}" -c "$f" -o "$obj"
    fi
    OBJS+=("$obj")
done

for f in "$HENGE"/devices/*.c; do
    base="$(basename "${f%.c}")"
    obj="$OB/devices/${base}.o"
    "${CC[@]}" "${CFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
done

"${CC[@]}" "${CFLAGS[@]}" -fobjc-arc -Wno-deprecated-declarations -c "$HENGE/devices/pvg_metal.m" -o "$OB/devices/pvg_metal.o"
OBJS+=("$OB/devices/pvg_metal.o")

HOST_SRCS=(
    prof_ios.c jit_region.c disk.c vm.c legacy_vmm.c legacy_vmm_policy.c
    snapshot.c dt_fixup.c net_wait.c dns_proxy.c share.c native_touch.c
    audio_mac.c hvsparse.c diskgrow.c usb_host.c net_stub.c
)
for src in "${HOST_SRCS[@]}"; do
    f="$HENGE/host/$src"
    base="${src%.c}"
    obj="$OB/host/${base}.o"
    "${CC[@]}" "${CFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
done

"${CC[@]}" -c "$HENGE/host/enter.S" -o "$OB/host/enter.o"
OBJS+=("$OB/host/enter.o")

"${CC[@]}" "${CFLAGS[@]}" -c "$HENGE/ios/Native/henge-vm.c" -o "$OB/native/henge-vm.o"
"${CC[@]}" "${CFLAGS[@]}" -c "$HENGE/ios/Native/henge-ios-jit.c" -o "$OB/native/henge-ios-jit.o"
"${CC[@]}" -c "$HENGE/ios/Native/henge-brk.S" -o "$OB/native/henge-brk.o"
OBJS+=("$OB/native/henge-vm.o" "$OB/native/henge-ios-jit.o" "$OB/native/henge-brk.o")

OUT_LIB="$HENGE/build/ios/libhengevm.a"
rm -f "$OUT_LIB"
xcrun --sdk iphoneos libtool -static -no_warning_for_no_symbols -o "$OUT_LIB" "${OBJS[@]}"
ls -lh "$OUT_LIB" "$HENGE/build/ios/libhengerestore.a"
