#!/bin/sh
# Builds a test program: port/vita/build_app.sh NAME TITLEID "Title" [FILE...] -> build/vita/NAME/NAME.vpk
# (NAME.c beside this script; each FILE goes into the package's root, app0:). Needs VITASDK (finding 299).
set -e
name=$1 id=$2 title=$3; shift 3
bin=${VITASDK:?}/bin out=build/vita/$name
mkdir -p "$out"
"$bin/arm-vita-eabi-gcc" -O2 -Wall -mcpu=cortex-a9 -mfpu=neon -Wl,-q -Iport/render/include "port/vita/$name.c" -o "$out/$name.elf" \
    -lvitaGL -lvita2d -lvitashark -lSceShaccCgExt -lSceShaccCg_stub -lmathneon -ltaihen_stub -lSceKernelDmacMgr_stub \
    -lSceGxm_stub -lSceDisplay_stub -lSceCtrl_stub -lSceAppMgr_stub -lSceCommonDialog_stub -lSceSysmodule_stub \
    -lScePgf_stub -lScePvf_stub -lfreetype -lpng -ljpeg -lbz2 -lz -lstdc++ -lm
"$bin/vita-elf-create" "$out/$name.elf" "$out/$name.velf" > /dev/null
"$bin/vita-make-fself" -c "$out/$name.velf" "$out/eboot.bin"
"$bin/vita-mksfoex" -s TITLE_ID="$id" "$title" "$out/param.sfo"
n=$#
while [ "$n" -gt 0 ]; do
    file=$1; shift
    set -- "$@" -a "$file=$(basename "$file")"
    n=$((n - 1))
done
"$bin/vita-pack-vpk" -s "$out/param.sfo" -b "$out/eboot.bin" "$@" "$out/$name.vpk"
echo "$out/$name.vpk"
