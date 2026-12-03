#!/bin/bash
# Build m3b3c.elf: the loader payload that embeds the ps5vk module (mod-native.elf) as a raw binary and
# loads it into the game, resolving its ~297 imports. Reuses m3b2's threadblob + alloc_shared.
set -euo pipefail
SDK=${PS5_PAYLOAD_SDK:-$HOME/rps5/toolchain/ps5-payload-sdk}
LLVM_BIN=${LLVM_BIN:-$HOME/rps5/toolchain/LLVM-22.1.8-Linux-X64/bin}
export PATH=$LLVM_BIN:$PATH
export LLVM_CONFIG=$LLVM_BIN/llvm-config
export LD_LIBRARY_PATH=$HOME/rps5/shimlib:${LD_LIBRARY_PATH:-}
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
M2="$(cd "$HERE/../m3b2" && pwd)"
M2R="$(cd "$HERE/../m2r" && pwd)"  # reg_shared.h (the reghook's struct: pre-allocated module region)

# 0. which build: G6_ZEROCOPY=1 = the zero-copy build (not validated) with the driver that has
#    ps5vk_ps5_memory_at (~/drv-203/ps5vk-133r57b-dbg-zc); default = item 15's display-paced
#    build with the plain debug driver (~/drv-203/ps5vk-133r57b-dbg). VK= overrides either.
export G6_ZEROCOPY=${G6_ZEROCOPY:-0}
# the driver archives: the owner's local drv-203 if present, else the repo's vendored copy (driver/prebuilt; BUILD.md).
# The zero-copy build (-zc) is not vendored. Override VK to point at your own driver build.
VK_REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/driver/prebuilt"
if [ "$G6_ZEROCOPY" = 1 ]; then
  export VK=${VK:-$HOME/drv-203/ps5vk-133r57b-dbg-zc}
elif [ -z "${VK:-}" ]; then
  if [ -d "$HOME/drv-203/ps5vk-133r57b-dbg/lib" ]; then export VK="$HOME/drv-203/ps5vk-133r57b-dbg"; else export VK="$VK_REPO"; fi
fi
echo "build-m3b3c: G6_ZEROCOPY=$G6_ZEROCOPY, driver $VK"

# 1. build the module (build-lsfg.sh -> $STAGE/g6mod/lsfg/mod-native.elf; G6_STAGE, default /tmp)
STAGE="${G6_STAGE:-/tmp}"
export G6_STAGE="$STAGE"
bash "$HERE/setup.sh" > /dev/null
bash "$HERE/build-lsfg.sh" > /dev/null

# 2. embed the module as a raw binary object (symbols _binary_vk_bin_start/_end; relative path avoids the /tmp/ prefix)
cp "$STAGE/g6mod/lsfg/mod-native.elf" "$HERE/vk.bin"
(cd "$HERE" && "$LLVM_BIN/ld.lld" -m elf_x86_64 -r -b binary -o vk_blob.o vk.bin)

# 2b. embed the player's Lossless.dll (written to /data/ps5-lsfg/ by the payload before loading the module).
#     G6_LSFG_OPTIONAL=1 without a DLL: none embedded; the module runs MOTION / FSR3, and LSFG if the player's own copy
#     is in /data/ps5-lsfg. Otherwise the DLL is required.
DLL="${LOSSLESS_DLL:-$HERE/../../Lossless.dll}"  # your copy: the repo root, or LOSSLESS_DLL
DEFS=(-DM3B3C_LSFG_OPTIONAL="${G6_LSFG_OPTIONAL:-0}"); DLLO=()
if [ -f "$DLL" ]; then
  cp "$DLL" "$HERE/lossless.bin"
  (cd "$HERE" && "$LLVM_BIN/ld.lld" -m elf_x86_64 -r -b binary -o lossless_blob.o lossless.bin)
  DLLO=("$HERE/lossless_blob.o")
elif [ "${G6_LSFG_OPTIONAL:-0}" = 1 ]; then
  echo "build-m3b3c: no Lossless.dll at $DLL - building without one (G6_LSFG_OPTIONAL=1)"
  DEFS+=(-DM3B3C_EMBED_DLL=0)
else
  echo "build-m3b3c: no Lossless.dll at $DLL (set LOSSLESS_DLL, or G6_LSFG_OPTIONAL=1 for a build without LSFG)" >&2
  exit 1
fi

# 3. compile the loader + link the blobs
# the payload's name: m3b3c.elf, or m3b3c-120.elf for the 40->120 build (G6_MULTIGEN=1); OUT= overrides
if [ "${G6_MULTIGEN:-0}" = 1 ]; then OUT=${OUT:-m3b3c-120.elf}; else OUT=${OUT:-m3b3c.elf}; fi
rm -f "$HERE/$OUT"
"$SDK/bin/prospero-clang" -Wall -Wextra -Werror -O2 -I"$HERE" -I"$M2" -I"$M2R" "${DEFS[@]}" -o "$HERE/$OUT" "$HERE/m3b3c.c" "$HERE/vk_blob.o" "${DLLO[@]}" \
  2>&1 | grep -v 'no version information' || true
test -s "$HERE/$OUT" || { echo "BUILD FAILED: m3b3c"; exit 1; }
ls -la "$HERE/$OUT"
sha256sum "$HERE/$OUT"
