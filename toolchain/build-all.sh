#!/bin/bash
# Build the in-game module (40->120, motion-vector frame generation) and the one-file tester payload with the local
# toolchain (toolchain/setup.sh first; PS5SX2=<checkout> in the environment). Output: native/one/ps5-fg-tester.elf.
# G6_LSFG_OPTIONAL=1: the tester payload runs without a Lossless.dll (motion vectors only) and offers LSFG when the
# player's 3.2.2.0 DLL is in /data/ps5-lsfg (LSFG=1 builds one that requires the DLL).
set -euo pipefail
TC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; REPO="$TC/.."; M3="$REPO/native/m3b3"
(
  . "$TC/env.sh"
  export G6_MULTIGEN=1 G6_INLINE=1 G6_MVFG=1
  [ "${LSFG:-0}" = 1 ] || export G6_LSFG_OPTIONAL=1
  bash "$M3/gen_mvfg_spv_h.sh"
  bash "$M3/gen_copyin_spv_h.sh"
  bash "$M3/setup.sh" > /dev/null
  bash "$M3/build-lsfg.sh" > "$TC/module-build.log" 2>&1 || { tail -20 "$TC/module-build.log"; exit 1; }
  cp "${G6_STAGE:-/tmp}"/g6mod/lsfg/mod-native.elf "$M3/vk.bin"
  (cd "$M3" && "$LLD" -m elf_x86_64 -r -b binary -o vk_blob.o vk.bin)
  file_size() { stat -c %s "$1" 2>/dev/null || stat -f %z "$1"; }
  sha256_short() { (sha256sum "$1" 2>/dev/null || shasum -a 256 "$1") | cut -c1-8; }
  echo "module $(sha256_short "$M3/vk.bin") ($(file_size "$M3/vk.bin") bytes)"
)
# the loader payload: the newer payload SDK (toolchain/ps5-payload-sdk), picked by native/one/build.sh itself
VARIANT=120 TESTER=1 bash "$REPO/native/one/build.sh" | tail -1
