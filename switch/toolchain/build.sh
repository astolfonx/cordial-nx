#!/bin/bash
# Builds witchbrew.nro without devkitPro: zig's clang, newlib, libnx, libc++ and
# Mesa from source, then the port. Needs git, make, gcc and python3 with venv.
#   switch/toolchain/build.sh [--emulator] [stage...]   stages: see the end; all by default
#   --emulator   witchbrew-emulator.nro, for Eden, which starts it without hbmenu;
#                the console's witchbrew.nro is left alone. See docs/switch.md.
#   WORK=dir   where everything goes (default switch/build, about 1.2 GB)
set -euo pipefail
EMU= OUT=witchbrew STAGES=()
for a; do
  case $a in
    --emulator) EMU=-emulator OUT=witchbrew-emulator;;
    tools|newlib|runtime|mesa|port|check) STAGES+=("$a");;
    *) echo "build.sh: what is \"$a\"? Use [--emulator] [tools|newlib|runtime|mesa|port|check]..." >&2; exit 2;;
  esac
done
case $(uname -s) in MINGW*|MSYS*|CYGWIN*) IS_WIN=1;; *) IS_WIN=0;; esac
export HERE=$(cd "$(dirname "$0")" && pwd) W=${WORK:-$(cd "$(dirname "$0")/.." && pwd)/build}
SW=$HERE/.. ROOT=$(cd "$HERE/../.." && pwd) J=$(nproc 2>/dev/null || echo 2)
mkdir -p "$W"/{wrap,lib,obj,pc,log}; W=$(cd "$W" && pwd); SW=$(cd "$SW" && pwd)
if [ -d "$W/venv/Scripts" ]; then VENV_BIN=$W/venv/Scripts; else VENV_BIN=$W/venv/bin; fi
export PATH=$W/wrap:$VENV_BIN:$PATH
P=$W/sysroot/aarch64-none-elf N=$W/libnx/nx
say() { printf '\n== %s\n' "$*"; }
native_path() { if [ "$IS_WIN" = 1 ] && command -v cygpath >/dev/null; then cygpath -m "$1"; else printf '%s' "$1"; fi; }

fetch() {  # dir url commit
  [ "$(git -C "$W/$1" rev-parse HEAD 2>/dev/null)" = "$3" ] && return
  rm -rf "${W:?}/$1"; git init -q "$W/$1"
  git -C "$W/$1" fetch -q --depth 1 "$2" "$3"; git -C "$W/$1" checkout -q FETCH_HEAD
}
# Compiles the sources on stdin that changed, into $W/obj/<dir>/. Flags follow.
objects() {
  local d=$W/obj/$1; shift; mkdir -p "$d"; export d FLAGS="$*"
  one() {
    local o=$d/$(echo "${1#"$2"/}" | tr '/ ' '__').o c=mcc
    [ "$o" -nt "$1" ] && [ -z "${FORCE:-}" ] && return
    case $1 in *.cpp) c=mc++;; esac
    eval "$c -c \"$1\" -o \"$o\" $FLAGS" 2>"$o.err" && rm -f "$o.err" && return
    rm -f "$o"; echo "FAILED $1"; grep -m3 error: "$o.err"; return 1
  }
  export -f one; xargs -P"$J" -I{} bash -c 'one "$1" "$2"' _ {} "$SRC"
}

tools() {
  if [ "$IS_WIN" = 1 ] && command -v meson >/dev/null; then
    : # Using system MSYS2 UCRT64 meson/python/mako
  elif [ ! -x "$VENV_BIN/meson" ] && [ ! -x "$VENV_BIN/meson.exe" ]; then
    python3 -m venv "$W/venv"
    if [ -d "$W/venv/Scripts" ]; then VENV_BIN=$W/venv/Scripts; else VENV_BIN=$W/venv/bin; fi
    export PATH=$W/wrap:$VENV_BIN:$PATH
    if [ "$IS_WIN" = 1 ]; then
      echo "build.sh: meson not found. In MSYS2 UCRT64 install it with: pacman -S --needed mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-python-mako mingw-w64-ucrt-x86_64-python-setuptools" >&2
      exit 1
    else
      pip install -q ziglang==0.17.1 cmake ninja meson==1.5.2 mako packaging setuptools==80.9.0
    fi
  fi
  if [ "$IS_WIN" = 1 ] && ! command -v zig >/dev/null; then
    echo "build.sh: zig not found. In MSYS2 UCRT64 install it with: pacman -S --needed mingw-w64-ucrt-x86_64-zig" >&2
    exit 1
  fi
  fetch newlib https://github.com/devkitPro/newlib 57bd8e1ade3cf46d2e61a72516ac8bfaf8fdfd62
  fetch libnx https://github.com/switchbrew/libnx 846b36ed45ee65afaafc683edc77cb115b58c689
  fetch mesa https://github.com/devkitPro/mesa 05fc4b1d449b8fe12cf1a47b46c4a1c1f4e4e3a6
  fetch libdrm_nouveau https://github.com/devkitPro/libdrm_nouveau 137265185c95cf58ce94c7afecba14f895dac2a7
  fetch switch-tools https://github.com/switchbrew/switch-tools 22756068dd0ed6ff9734c59cb4f99ebd3f62555b
  fetch lz4 https://github.com/lz4/lz4 401e54b2d456bb3f65907fec80fc9e7ab5ee5f6a
  [ -f "$ROOT/third_party/libjnivm/CMakeLists.txt" ] || git -C "$ROOT" submodule update --init third_party/libjnivm 2>/dev/null || true
  # AOSP's flex, bison and m4 for x86-64 Linux, for machines without them.
  if ! command -v flex bison m4 >/dev/null || [ "$(command -v flex bison m4 | wc -l)" != 3 ]; then
    if [ "$IS_WIN" = 1 ]; then
      echo "build.sh: missing flex, bison or m4. In MSYS2 install them with: pacman -S --needed flex bison m4" >&2
      exit 1
    fi
    if [ ! -x "$W/aosp/linux-x86/bin/m4" ]; then
      rm -rf "$W/aosp"; git clone -q --depth 1 --filter=blob:none --no-checkout -b lineage-21.0 https://github.com/LineageOS/android_prebuilts_build-tools "$W/aosp"
      git -C "$W/aosp" sparse-checkout init --no-cone
      printf '%s\n' /common/bison/ /linux-x86/bin/{m4,bison,flex} '/linux-x86/lib64/libc++*' > "$W/aosp/.git/info/sparse-checkout"
      git -C "$W/aosp" checkout -q
    fi
    for t in m4 bison flex; do
      printf '#!/bin/sh\nexport M4=%s/aosp/linux-x86/bin/m4 BISON_PKGDATADIR=%s/aosp/common/bison\nexec %s/aosp/linux-x86/bin/%s "$@"\n' "$W" "$W" "$W" $t > "$W/wrap/$t"
      chmod +x "$W/wrap/$t"
    done
  fi
  # Into a copy: the submodule stays as it is checked out (or fetch directly in a standalone repo).
  if [ ! -d "$W/libjnivm" ]; then
    if [ -f "$ROOT/third_party/libjnivm/CMakeLists.txt" ]; then
      cp -r "$ROOT/third_party/libjnivm" "$W/libjnivm"; rm -rf "$W/libjnivm/.git"
    else
      fetch libjnivm https://github.com/ChristopherHX/libjnivm f24b98c198fcc5c59a68d1efadd3f5791eb01c2e
    fi
    patch -s -d "$W/libjnivm" -p1 < "$ROOT/patches/0009-libjnivm-say-what-was-not-found.patch"
  fi
  [ -e "$W/libnx/.patched" ] || { git -C "$W/libnx" apply "$HERE/patches/libnx-clang.patch"; touch "$W/libnx/.patched"; }
  [ -e "$W/mesa/.patched" ] || { for p in gl_XML glX_XML; do patch -s -d "$W/mesa" -p1 < "$HERE/patches/mesa-$p.patch"; done; touch "$W/mesa/.patched"; }
  gcc -O2 -w -o "$W/wrap/nacptool" "$W/switch-tools/src/nacptool.c"
  gcc -O2 -w -I"$W/lz4/lib" -o "$W/wrap/elf2nro" "$W"/switch-tools/src/{elf2nro,romfs,filepath}.c "$W/lz4/lib/lz4.c"
}
newlib() {
  [ -e "$P/lib/libc.a" ] && return
  mkdir -p "$W/obj/newlib" "$W/newlib/libgloss/doc"; touch "$W/newlib/libgloss/doc/porting.info"
  ( cd "$W/obj/newlib"
    ../../newlib/configure --disable-newlib-supplied-syscalls --enable-newlib-mb --disable-newlib-wide-orient \
      --enable-newlib-register-fini --disable-multilib --target=aarch64-none-elf --prefix="$W/sysroot" \
      CFLAGS_FOR_TARGET="-O2 -w -ffunction-sections -fdata-sections -fPIC -march=armv8-a+crc+crypto" CFLAGS="-O1 -w" MAKEINFO=true
    make -j"$J" MAKEINFO=true; make install MAKEINFO=true ) > "$W/log/newlib.log" 2>&1 || { tail -20 "$W/log/newlib.log"; exit 1; }
}
runtime() {
  "$Z/zig" build-lib -target aarch64-freestanding-none -O ReleaseSmall -fPIC --cache-dir "$W/zc" --global-cache-dir "$W/zc" \
    --name rt -femit-bin="$W/lib/librt.a" "$Z/lib/compiler_rt.zig"
  mcc -c "$HERE/crt.c" -o "$W/obj/crt.o" -std=gnu17 -O2 -D_GNU_SOURCE
  { echo '#include <stddef.h>'; echo '#include <stdint.h>'
    echo 'extern const uint8_t default_font_bin[], default_font_bin_end[]; extern const uint32_t default_font_bin_size;'; } > "$W/obj/default_font_bin.h"
  mkdir -p "$W/obj/libnx"; printf '.section .rodata\n.balign 8\n.global default_font_bin, default_font_bin_end, default_font_bin_size\ndefault_font_bin:\n.incbin "%s"\ndefault_font_bin_end:\n.balign 4\ndefault_font_bin_size: .word default_font_bin_end - default_font_bin\n' \
    "$(native_path "$N/data/default_font.bin")" > "$W/obj/font.s"
  aarch64-none-elf-gcc -c "$W/obj/font.s" -o "$W/obj/libnx/font.o"
  SRC=$N/source; find "$N/source" -name '*.c' -o -name '*.s' |
    objects libnx -O2 -w -mtune=cortex-a57 -DLIBNX_NO_DEPRECATION -I"$N/include" -I"$N/include/switch" -I"$W/obj"
  SRC=$Z/lib
  grep '^libunwind' "$HERE/cxx-sources.txt" | sed "s#^#$Z/lib/#" | objects cxx -O2 -w -fexceptions -funwind-tables -D_LIBUNWIND_IS_BAREMETAL \
    -D_LIBUNWIND_IS_NATIVE_ONLY -D__eh_frame_start=__witchbrew_eh_start -D__eh_frame_end=__witchbrew_eh_end -I"$Z/lib/libunwind/include"
  local cxx="-std=c++23 -O2 -w -fexceptions -frtti -funwind-tables -D_GNU_SOURCE -DLIBCXX_BUILDING_LIBCXXABI -I$Z/lib/libcxx/src -I$Z/lib/libcxx/libc -I$Z/lib/libcxxabi/src"
  grep '^libcxx/' "$HERE/cxx-sources.txt" | sed "s#^#$Z/lib/#" | objects cxx $cxx -D_LIBCPP_BUILDING_LIBRARY -DLIBCPP_BUILDING_LIBRARY
  grep '^libcxxabi/' "$HERE/cxx-sources.txt" | sed "s#^#$Z/lib/#" | objects cxx $cxx -D_LIBCXXABI_BUILDING_LIBRARY \
    -D_LIBCPP_ENABLE_CXX17_REMOVED_UNEXPECTED_FUNCTIONS -DLIBCXXABI_USE_LLVM_UNWINDER=1
  rm -f "$W"/lib/lib{nx,cxx}.a
  aarch64-none-elf-ar rcs "$W/lib/libnx.a" "$W"/obj/libnx/*.o; aarch64-none-elf-ar rcs "$W/lib/libcxx.a" "$W"/obj/cxx/*.o
}
mesa() {
  SRC=$W/libdrm_nouveau/source; ls "$SRC"/*.c | objects drm -std=gnu11 -O2 -w -I"$W/libdrm_nouveau/include"
  rm -f "$W/lib/libdrm_nouveau.a"; aarch64-none-elf-ar rcs "$W/lib/libdrm_nouveau.a" "$W"/obj/drm/*.o
  printf 'Name: libdrm_nouveau\nDescription: nouveau over nvservices\nVersion: 9.9.99\nLibs: -L%s/lib -ldrm_nouveau\nCflags: -I%s/libdrm_nouveau/include\n' "$W" "$W" > "$W/pc/libdrm_nouveau.pc"
  if [ "$IS_WIN" = 1 ]; then
    cat > "$W/cross.txt" <<END
[binaries]
c = ['sh', '$W/wrap/mcc']
cpp = ['sh', '$W/wrap/mc++']
ar = ['sh', '$W/wrap/aarch64-none-elf-ar']
strip = 'true'
pkg-config = ['sh', '$W/wrap/pkgconf']
[properties]
needs_exe_wrapper = true
[built-in options]
c_args = ['-DHAVE_TIMESPEC_GET', '-w']
cpp_args = ['-DHAVE_TIMESPEC_GET', '-w']
[host_machine]
system = 'horizon'
cpu_family = 'aarch64'
cpu = 'cortex-a57'
endian = 'little'
END
  else
    cat > "$W/cross.txt" <<END
[binaries]
c = '$W/wrap/mcc'
cpp = '$W/wrap/mc++'
ar = '$W/wrap/aarch64-none-elf-ar'
strip = '/bin/true'
pkg-config = '$W/wrap/pkgconf'
[properties]
needs_exe_wrapper = true
[built-in options]
c_args = ['-DHAVE_TIMESPEC_GET', '-w']
cpp_args = ['-DHAVE_TIMESPEC_GET', '-w']
[host_machine]
system = 'horizon'
cpu_family = 'aarch64'
cpu = 'cortex-a57'
endian = 'little'
END
  fi
  { [ -e "$W/obj/mesa/build.ninja" ] || MSYS2_ARG_CONV_EXCL="--prefix=" meson setup --buildtype=plain --optimization=2 -Dlmsensors=false --cross-file="$W/cross.txt" \
      --default-library=static -Db_ndebug=true --prefix="$W/mesa-out" --libdir=lib "$W/obj/mesa" "$W/mesa"
    ninja -C "$W/obj/mesa" install; } > "$W/log/mesa.log" 2>&1 || { grep -m5 "error:\|ERROR" "$W/log/mesa.log"; exit 1; }
}
port() {
  local NW=$(native_path "$W") NSW=$(native_path "$SW") NROOT=$(native_path "$ROOT")
  local c="-O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DWITCHBREW_MESA ${EMU:+-DWITCHBREW_EMULATOR} -I$NSW/compat -I$NW/mesa-out/include"
  SRC=$SW/source; ls "$SRC"/*.c "$SRC"/*.s | FORCE=1 objects port$EMU -std=gnu17 -fno-builtin-memset $c
  local j="-I$NSW/compat -std=c++17 -include exception -O2 -w -fexceptions -frtti -funwind-tables -D_GNU_SOURCE -DHAVE_LOGGER -DJNI_DEBUG -DEnableJNIVMGC -DJNIVM_FAKE_JNI_SYNTAX=0 -I$NW/libjnivm/include -I$NROOT/native/jnivm_logger -I$NROOT/native"
  SRC=$W/libjnivm; find "$SRC/src" -name '*.cpp' | grep -v 'fake-jni\|baron\|/tests/\|/examples/' | objects jnivm $j
  SRC=$ROOT/native; { for f in accessibility android_classes audio_classes battery clipboard cookies deeplink game_activity init_params \
      jni_shim legacy_stdio local_storage opensles permissions_transport platform_classes quote_interface unanswered_classes; do echo "$SRC/$f.cpp"; done
    ls "$SRC"/jnivm_logger/*.cpp; } | FORCE=1 objects native $j
  SRC=$SW/source; ls "$SRC"/*.cpp | FORCE=1 objects port$EMU $j ${EMU:+-DWITCHBREW_EMULATOR} -I"$NSW/source" "-DFLAG_NAMES_FILE='\"$NSW/native-flag-names.txt\"'"
  link "$W/$OUT.elf" "$W/obj/port$EMU"/*.o
  nacptool --create Witchbrew witchbrew "$(cat "$ROOT/VERSION")" "$W/witchbrew.nacp"
  elf2nro "$W/$OUT.elf" "$W/$OUT.nro" --nacp="$W/witchbrew.nacp"
  ls -l "$W/$OUT.nro"
}
link() {  # out objects...
  local o=$1; shift
  "$Z/zig" ld.lld -m aarch64elf -T "$HERE/switch.ld" -pie --no-dynamic-linker --gc-sections -z text -z now --eh-frame-hdr -Map "$o.map" \
    "$W/obj/crt.o" "$@" "$W"/obj/{native,jnivm}/*.o --start-group "$W"/mesa-out/lib/lib{EGL,GLESv2,glapi}.a "$W"/lib/lib{drm_nouveau,cxx,nx,rt}.a \
    "$P"/lib/lib{sysbase,c,m,pthread}.a --end-group -o "$o"
}
# The port's own objects under a model of Horizon's kernel; see tests/horizon.py.
check() {
  pip install -q unicorn capstone lief
  local T=$SW/tests R=$W/test-root m; mkdir -p "$R"/switch/witchbrew/{lib,data/files}
  mcc -c "$T/test_main.c" -o "$W/obj/test_main$EMU.o" -std=gnu17 -O1 ${EMU:+-DWITCHBREW_EMULATOR}
  mc++ -c "$T/throws.cpp" -o "$W/obj/throws.o" -D_GNU_SOURCE -std=c++17 -include exception -O1 -w -fexceptions
  rm -f "$R"/switch/witchbrew/data/secure/*; mkdir -p "$R/switch/witchbrew/data/secure"
  link "$W/test$EMU.elf" "$W"/obj/{test_main$EMU,throws}.o ${EMU:+--wrap=sendto --wrap=recvfrom --wrap=poll --wrap=setsockopt} \
    $(ls "$W/obj/port$EMU"/*.o | grep -v '/main.c.o\|/start.cpp.o')
  "$Z/zig" clang --target=aarch64-linux-android29 -O1 -fPIC -fvisibility=hidden -fstack-protector-all -mno-outline-atomics -ffreestanding \
    -c "$T/engine.c" -o "$W/obj/engine.o"
  # Every mapping costs the model time, and the emulator build has many more.
  local modes=("- android" "- relr" "x android --keep-x8" "j0 android" "j1 android" "j2 android")
  [ -z "$EMU" ] || modes=("- android --emulator" "j0 android --emulator" "j1 android --emulator" "j2 android --emulator")
  for m in "${modes[@]}"; do
    set -- $m; say "test: mode $1, $2 relocations ${3:-}"
    "$Z/zig" ld.lld -m aarch64linux -shared -soname libengine.so --hash-style=gnu --pack-dyn-relocs=$2 -z relro -z now --eh-frame-hdr \
      --unresolved-symbols=ignore-all "$W/obj/engine.o" -o "$R/switch/witchbrew/lib/libengine.so"
    echo $1 > "$R/switch/witchbrew/mode"
    python "$T/horizon.py" "$W/test$EMU.elf" --root "$R" --limit ${EMU:+1}200 --blocks 600 ${3:-} ${EMU:+--heap 48}
  done
}

make_shim() {
  local name=$1 target=$2
  printf '#!/bin/sh\nTOOL_NAME=%s exec "%s" "$@"\n' "$name" "$target" > "$W/wrap/$name"
  chmod +x "$W/wrap/$name"
}
for t in gcc g++ cc as ld ar ranlib strip; do make_shim "aarch64-none-elf-$t" "$HERE/wrap/tool"; done
make_shim mcc "$HERE/wrap/tool"; make_shim mc++ "$HERE/wrap/tool"
printf '#!/bin/sh\nexec python3 "%s" "$@"\n' "$HERE/wrap/pkgconf" > "$W/wrap/pkgconf"
chmod +x "$W/wrap/pkgconf"
[ ${#STAGES[@]} != 0 ] || STAGES=(tools newlib runtime mesa port check)
for s in "${STAGES[@]}"; do
  if [ $s != tools ]; then
    if [ "$IS_WIN" = 1 ] && command -v zig >/dev/null; then
      export Z=$(native_path "$(dirname "$(command -v zig)")")
    else
      export Z=$(native_path "$("$VENV_BIN/python" -c 'import ziglang,os;print(os.path.dirname(ziglang.__file__))')")
    fi
  fi
  say $s; $s
done
