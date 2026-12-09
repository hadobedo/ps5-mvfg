#!/bin/bash
# M3c: build the LSFG bring-up module (lsfg_test.cpp + Lossless Scaling frame-gen sources + VMA + the driver).
# ORBIS_VULKAN makes the LSFG sources use our VKLoader (function pointers) instead of static vk* prototypes.
set -euo pipefail
export PS5_PAYLOAD_SDK=${PS5_PAYLOAD_SDK:-$HOME/ps5sx2-build/deps/sdk285}
SDK=$PS5_PAYLOAD_SDK
NAT=${NAT:-${PS5SX2_NATIVE:-$HOME/ps2wt/leave192/ps5/proto/native}}
HERE_ORBIS=${HERE_ORBIS:-${PS5SX2_COREORBIS:-$HOME/ps2wt/leave192/ps5/coreorbis}}
CC="$NAT/tooling/prospero-clang18"
LLD=${LLD:-ld.lld-18}
OBJCOPY=${OBJCOPY:-llvm-objcopy-18}
AR=${AR:-llvm-ar-18}
TOOL="${TOOL:-${G6_STAGE:-/tmp}/g6mod/ps5-native-tool}"
# the driver archives: the owner's locally built drv-203 if present, else the repo's vendored copy (driver/prebuilt).
# Override VK to point at your own build. (BUILD.md)
VK_REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/driver/prebuilt"
if [ -z "${VK:-}" ]; then
  if [ -d "$HOME/drv-203/ps5vk-133r57b-dbg/lib" ]; then VK="$HOME/drv-203/ps5vk-133r57b-dbg"; else VK="$VK_REPO"; fi
fi
VULKAN_INC=${VULKAN_INC:-$HOME/build-328/3rdparty/vulkan/include}
LSFG_DIR="${G6_STAGE:-/tmp}/lsfg-src"
HERE="${G6_STAGE:-/tmp}"
MAP="${G6_STAGE:-/tmp}/g6-module.map"
O="${G6_STAGE:-/tmp}/g6mod/lsfg"; rm -rf "$O"; mkdir -p "$O"

CFLAGS="-std=c++20 -O2 -march=znver2 -msse4.1 -mavx2 -mno-vzeroupper -fno-exceptions -fPIC -fvisibility=hidden \
  -ffunction-sections -fdata-sections -DORBIS_VULKAN -I$VULKAN_INC -I$LSFG_DIR -I$HERE/vkloader"

echo "=== compile LSFG sources ==="
for f in lossless_dll lsfg_alpha lsfg_backend lsfg_beta lsfg_chain lsfg_common lsfg_delta lsfg_gamma \
         lsfg_generate lsfg_mipmaps lsfg_shaders lsfg_translate lsfg_vk; do
  sh "$CC" $CFLAGS -c "$LSFG_DIR/$f.cpp" -o "$O/$f.o" 2>&1 | grep -v 'no version' || true
done

echo "=== compile VKLoader + VMA ==="
sh "$CC" $CFLAGS -c "$HERE/vkloader/VKLoader.cpp" -o "$O/VKLoader.o" 2>&1 | grep -v 'no version' || true
sh "$CC" $CFLAGS -c "$HERE/vkloader/vk_mem_alloc.cpp" -o "$O/vk_mem_alloc.o" 2>&1 | grep -v 'no version' || true

echo "=== compile the module ==="
sh "$CC" $CFLAGS -c "$HERE/lsfg_test.cpp" -o "$O/lsfg_test.o" 2>&1 | grep -v 'no version' || true

echo "=== compile the allocator override (large allocs -> direct memory) ==="
sh "$CC" $CFLAGS -c "$HERE/heap.cpp" -o "$O/heap.o" 2>&1 | grep -v 'no version' || true

echo "=== compile the process-global emutls replacement (per-thread pthread keys are broken in the title) ==="
sh "$CC" $CFLAGS -c "$HERE/emutls_simple.cpp" -o "$O/emutls_simple.o" 2>&1 | grep -v 'no version' || true

echo "=== compile app_crt + app_cpp_runtime (full C++ runtime init) ==="
sh "$CC" $CFLAGS -c "$NAT/tooling/native/app_crt.cpp" -o "$O/app_crt.o" 2>&1 | grep -v 'no version' || true
sh "$CC" $CFLAGS -c "$NAT/tooling/native/app_cpp_runtime.cpp" -o "$O/app_cpp_runtime.o" 2>&1 | grep -v 'no version' || true

echo "=== pie link ==="
# the driver's vkGetInstanceProcAddr (a function) collides with our VKLoader's function pointer of the same name;
# rename it in a copy of the archive, exactly as link-vk.sh does (the loader calls vk_icdGetInstanceProcAddr instead).
mkdir -p "$O/driver"
cp "$VK/lib/libps5vk.ps5.a" "$O/driver/libps5vk.ps5.a"
"$OBJCOPY" --redefine-sym vkGetInstanceProcAddr=ps5vk_driver_vkGetInstanceProcAddr "$O/driver/libps5vk.ps5.a"
# the prebuilt driver's logs (/data/ps5-*.txt) go to /data/ps5-fg/logs with everything else: its open and
# fopen become the module's wrappers (lsfg_test.cpp: ps5fg_log_open / ps5fg_log_fopen), which pass other paths through
cp "$VK/lib/libpsbc_driver.ps5.a" "$O/driver/libpsbc_driver.ps5.a"
for a in "$O/driver/libps5vk.ps5.a" "$O/driver/libpsbc_driver.ps5.a"; do
  "$OBJCOPY" --redefine-sym open=ps5fg_log_open --redefine-sym fopen=ps5fg_log_fopen "$a"
done
# Mesa's format unit-test table (util_format_test_cases, 2.9 MiB of read-only data in u_format_tests): nothing in the
# module uses it, but the whole-archive link below pulls it in. Out of the copy (V0.10 TEST 5U: it is what took the
# module past its 32 MiB region from TEST 5M on). An archive without it is left as it is.
if "$AR" t "$O/driver/libpsbc_driver.ps5.a" | grep -x 'u_format_tests.ps5.o' > /dev/null; then
  "$AR" d "$O/driver/libpsbc_driver.ps5.a" u_format_tests.ps5.o
  echo "driver: Mesa's format unit-test table left out (u_format_tests.ps5.o)"
fi

# STUB_DIR: the import stubs (default the SDK's); EXTRA_LIBS: more inputs for the pie link (e.g. libps5platform.a
# when the tooling's app_crt calls ps5_fp_ieee). Both for building against an SDK without the AGC stubs.
STUB_DIR=${STUB_DIR:-$SDK/target/lib}
# byte order (LC_ALL=C): libkernel.so must come before libkernel_stub_weak.so / libkernel_web.so, or the module's kernel
# imports bind to libkernel_web and the in-game loader cannot resolve them (macOS's default collation put them first)
STUBS=$(find "$STUB_DIR" -maxdepth 1 -name '*.so' ! -name 'libScePosixForWebKit.so' ! -name 'libSceGLSlimVSH.so' | LC_ALL=C sort)
# shellcheck disable=SC2086
# LLD_EXTRA: newer lld (>= 19) keeps undefined weak symbols as dynamic imports; the module needs lld 18's behaviour
# (they resolve to 0): pass LLD_EXTRA='-z nodynamic-undefined-weak' there.
"$LLD" -m elf_x86_64 -pie ${LLD_EXTRA:-} -z max-page-size=0x4000 -mllvm -emulated-tls --hash-style=gnu \
  -T "$NAT/tooling/native/ps5-pie.ld" -T "$HERE_ORBIS/orbis-shims/ehframe.ld" --eh-frame-hdr \
  --version-script "$MAP" -e module_start --no-dynamic-linker \
  -o "$O/llvm-pie.elf" \
  "$O/emutls_simple.o" "$O/lsfg_test.o" "$O/heap.o" "$O/VKLoader.o" "$O/vk_mem_alloc.o" "$O/app_crt.o" "$O/app_cpp_runtime.o" \
  "$O"/lossless_dll.o "$O"/lsfg_alpha.o "$O"/lsfg_backend.o "$O"/lsfg_beta.o "$O"/lsfg_chain.o \
  "$O"/lsfg_common.o "$O"/lsfg_delta.o "$O"/lsfg_gamma.o "$O"/lsfg_generate.o "$O"/lsfg_mipmaps.o \
  "$O"/lsfg_shaders.o "$O"/lsfg_translate.o "$O"/lsfg_vk.o \
  "$VK/lib/mesa-util/u_thread.o" "$VK/lib/mesa-util/anon_file.o" "$VK/lib/mesa-util/os_file.o" \
  --whole-archive \
  "$O/driver/libps5vk.ps5.a" "$VK/lib/libvk_runtime.ps5.a" \
  "$O/driver/libpsbc_driver.ps5.a" "$VK/lib/libpsbc_support.ps5.a" \
  --no-whole-archive \
  --as-needed $STUBS -L "$SDK/target/lib" \
  "$SDK/target/lib/libc++.a" "$SDK/target/lib/libc++abi.a" \
  "$SDK/target/lib/libunwind.a" ${EXTRA_LIBS:-} "$SDK/target/lib/libc.a" -lpthread

echo "=== native link ==="
"$TOOL" link --in "$O/llvm-pie.elf" --out "$O/mod-native.elf" \
  --stub-dir "$STUB_DIR" --module-sdk 0x02000009 --companion-sdk 0x08050001 --file-name "lsfg_test.prx"

echo "=== built $O/mod-native.elf ==="
ls -la "$O/mod-native.elf"
# The module must fit the region the launch hook reserves for it (m2r/reg_shared.h MOD_REGION_BYTES, 32 MiB): on a
# console where the game takes its full 6236 MiB block (a Pro with GAME TAA or PSSR off) the loader uses that region,
# and TEST 5M to 5T (0x2020000 to 0x2040000) did not fit - frame generation never started there. The span the loader
# computes: from the lowest PT_LOAD to the end of the highest, rounded up to 16 KiB. ALLOW_BIG_MODULE=1 only builds it.
python3 - "$O/mod-native.elf" <<'PYEOF'
import os, struct, sys
d = open(sys.argv[1], "rb").read()
phoff, = struct.unpack_from("<Q", d, 0x20)
phentsize, phnum = struct.unpack_from("<HH", d, 0x36)
lo, hi = None, 0
for k in range(phnum):
    t, _, _, va, _, _, msz, _ = struct.unpack_from("<IIQQQQQQ", d, phoff + k * phentsize)
    if t == 1:
        lo = va if lo is None else min(lo, va)
        hi = max(hi, va + msz)
span = (hi - lo + 0x3fff) & ~0x3fff
cap = 0x2000000
print("module span %#x of the %#x region (%d KiB to spare)" % (span, cap, (cap - span) // 1024))
if span > cap and os.environ.get("ALLOW_BIG_MODULE") != "1":
    sys.exit("FAIL: the module is past its 32 MiB region: on a Pro without PSSR frame generation would not start")
PYEOF
