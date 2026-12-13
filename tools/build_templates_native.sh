#!/bin/bash
# Builds the ROM-free Windows templates (MinGW cross build) and the ROM-free Linux x64 CLAP templates from the
# repository alone, in one run, into templates/ and templates/linux-x64/ (the same sets as the macOS templates of
# tools/build_templates_macos.sh: the seven single plug-ins and Emu-SC_Multi). Runs on an Ubuntu 24.04 runner
# (.github/workflows/native-templates.yml); needs mingw-w64, cmake, g++, libx11-dev, fonts-dejavu-extra, git, curl,
# python3 with Pillow and cairosvg.
# Work folder: $WORK (default build-native/ in the repository; Gearmulator, speexdsp and the objects of each target).
# Takes about 35 min without the cached Gearmulator libraries (about 20 min for the libraries, 8 min per target).
set -euo pipefail
R=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
S=$R/src
W=${WORK:-$R/build-native}
mkdir -p "$W" && cd "$W"

# speexdsp (resampler), the state used by the other templates
if [ ! -f speexdsp/libspeexdsp/resample.c ]; then
  rm -rf speexdsp; git init -q speexdsp
  (cd speexdsp && git remote add origin https://github.com/xiph/speexdsp.git \
     && git fetch -q --depth 1 origin 7a158783df74efe7c2d1c6ee8363c1e695c71226 && git checkout -q FETCH_HEAD)
fi
# 88emu libraries of both targets (Gearmulator in the recorded state with the patches of src/third_party/88emu)
LIB_NATIVE=$W/gearmulator/build88/source/ronaldo/88emu/88lib/lib88emu.a
LIB_WIN=$W/gearmulator/buildwin/source/ronaldo/88emu/88lib/lib88emu.a
{ [ -f "$LIB_NATIVE" ] && [ -f "$LIB_WIN" ]; } || GM_JOBS=$(nproc) bash "$S/tools/build_88emu.sh" "$W/gearmulator" "$S"
[ -f "$LIB_NATIVE" ] && [ -f "$LIB_WIN" ] || { echo "lib88emu.a is missing (Linux: $LIB_NATIVE, Windows: $LIB_WIN)" >&2; exit 1; }

# plugin.h from plugin.h.in with the values of CMakeLists.txt (what CMake's configure_file does) and the speexdsp headers
mkdir -p hdr/inc/speex
cp speexdsp/include/speex/*.h hdr/inc/speex/
printf '#ifndef __SPEEX_TYPES_H__\n#define __SPEEX_TYPES_H__\n#include <stdint.h>\ntypedef int16_t spx_int16_t; typedef uint16_t spx_uint16_t;\ntypedef int32_t spx_int32_t; typedef uint32_t spx_uint32_t;\n#endif\n' > hdr/inc/speex/speexdsp_config_types.h
python3 - "$S" > hdr/plugin.h << 'PY'
import re, sys
src = sys.argv[1]
cm = open(src + "/CMakeLists.txt", encoding="utf-8").read()
v = {k: x for k, x in re.findall(r'set\((PLUGIN_\w+)\s+"([^"]*)"\)', cm)}
ver = re.search(r"project\([^)]*VERSION\s+(\d+)\.(\d+)\.(\d+)", cm).groups()
v.update(PROJECT_VERSION=".".join(ver), PROJECT_VERSION_MAJOR=ver[0], PROJECT_VERSION_MINOR=ver[1], PROJECT_VERSION_PATCH=ver[2])
print(re.sub(r"@(\w+)@", lambda m: v[m.group(1)], open(src + "/src/plugin.h.in", encoding="utf-8").read()), end="")
PY

# the build functions filter the compiler output through grep (no match = exit code 1); the count below checks
set +e +o pipefail
FAIL=0
build_all() { # <target: windows|linux> <output folder of the templates> <extension of the linker output>
  local T=$1 K=$2 EXT=$3 B=$W/tpl-$1
  rm -rf "$B"; mkdir -p "$B/gen" && cd "$B" || return 1
  cp -r "$W/hdr/inc" inc; cp "$W/hdr/plugin.h" .
  local CCX CC FPIC=""
  if [ "$T" = windows ]; then
    CCX=x86_64-w64-mingw32-g++-posix; CC=x86_64-w64-mingw32-gcc-posix; unset NK_TARGET; LIB=$LIB_WIN
  else
    CCX=g++; CC=gcc; FPIC=-fPIC; export NK_TARGET=linux; LIB=$LIB_NATIVE
  fi
  $CC -O2 $FPIC -c -DFLOATING_POINT -DUSE_SSE -DUSE_SSE2 -DEXPORT= -Iinc -Iinc/speex -I"$W/speexdsp/libspeexdsp" "$W/speexdsp/libspeexdsp/resample.c" -o resample.o
  $CC -O2 $FPIC -c "$S/src/nuked-sc55/sha/sha224-256.c" -o sha.o
  export S CXX=$CCX OUTDIR=out_tpl GM=$W/gearmulator LIBW=$LIB
  . "$R/tools/winbuild/build2.sh"
  NK_SLOT_CAP=3506176 build "Nuked-SC55_v121" "Nuked-SC55 v1.21" 3 0x53355033 2 "SC-55 v1.21"
  NK_SLOT_CAP=3772416 build "Nuked-SC55_MkII" "Nuked-SC55 MkII" 5 0x5335504D 0 "SC-55mk2 v1.01 CTF"
  . "$R/tools/winbuild/build88.sh";    NK_SLOT_CAP=22085632 build88
  . "$R/tools/winbuild/build8850.sh";  NK_SLOT_CAP=36765696 build8850
  . "$R/tools/winbuild/build88o.sh";   NK_SLOT_CAP=8912896 build88o
  . "$R/tools/winbuild/build8820.sh";  NK_SLOT_CAP=27394048 build8820
  . "$R/tools/winbuild/buildmt32.sh";  NK_SLOT_CAP=4259840 buildmt32
  . "$R/tools/winbuild/buildmulti.sh"; NK_SLOT_CAP=68157440 buildmulti
  local n; n=$(ls out_tpl/*.$EXT 2>/dev/null | wc -l | tr -d ' ')
  if [ "$n" != 8 ]; then echo "$T: only $n of 8 plug-ins were built" >&2; ls -la out_tpl >&2; FAIL=1; cd "$W"; return 1; fi
  mkdir -p "$K"; rm -f "$K"/*.p256tpl
  for f in out_tpl/*.$EXT; do python3 "$S/tools/p256_builder/compact_template.py" "$f" "$K/$(basename "$f" .$EXT).p256tpl"; done
  cd "$W"
}
build_all windows "$R/templates" dll
build_all linux "$R/templates/linux-x64" so
[ "$FAIL" = 0 ] || exit 1
echo "Templates: $R/templates and $R/templates/linux-x64"
