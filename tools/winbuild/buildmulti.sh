# Build function for the single-file plug-in "Emu-SC_Multi" (issue #142, development branch): MT-32 / CM-32L, SC-55,
# SC-88 (Pro) and SC-8820 / SC-8850 in one plug-in on the 88emu core, the model is chosen at run time.
# Expects: S (plug-in sources), GM (Gearmulator checkout with patches), LIBW (lib88emu.a of the target), CXX,
#           NK_SLOT_CAP (ROM-free template, filled by p256_builder.build_multi) or ROMMULTI (a folder with the ROM sets;
#           the blobs are assembled by p256_builder.multi_plan() / la_blob() / multi_blob(), as the builder inserts them)
buildmulti() {
  F="Emu-SC_Multi"; N="Emu-SC Multi"
  if [ -n "$NK_SLOT_CAP" ]; then python3 $S/tools/gen_embedded_roms.py --slot gen/roms_multi.cpp 0 "Emu-SC Multi" $NK_SLOT_CAP
  else
    python3 -I -c "import sys; sys.path.insert(0, sys.argv[1]); import p256_builder as b; from pathlib import Path
m = b.multi_plan(b.scan_roms(Path(sys.argv[2])))
for loc, (_, r) in enumerate(next(x for x in b.MODELS if x[0] == 'la')[3]):
    if r in m['la']: open(f'gen/multi_{loc}.bin', 'wb').write(b.la_set_blob(r, m['la'][r])); print(f'{loc}=gen/multi_{loc}.bin')
for loc, _, dev, images in m['sets']:
    open(f'gen/multi_{loc}.bin', 'wb').write(b.multi_blob(dev, [(i, p.read_bytes()) for i, p in images])); print(f'{loc}=gen/multi_{loc}.bin')" \
      "${P256:-$S/..}" "$ROMMULTI" > gen/multi_list.txt
    python3 $S/tools/gen_embedded_roms.py gen/roms_multi.cpp 0 "Emu-SC Multi (embedded)" $(cat gen/multi_list.txt)
  fi
  O="${OUTDIR:-out2}"; mkdir -p "$O"
  # Panels of all models (the same graphics as the single-model plug-ins, see their build functions)
  A=$(gm_assets)
  python3 $S/tools/make_sc55_panel.py $A/sc55_panel.png mk1 gen/panel55_mk1.bgra >/dev/null
  python3 $S/tools/make_sc55_panel.py $A/sc55mk2_panel.png mk2 gen/panel55_mk2.bgra >/dev/null
  python3 $S/tools/make_sc55_sprites.py $A gen/sprites55.bgra >/dev/null
  python3 $S/tools/make_sc88orig_panel.py $A/sc88_panel.png gen/panel88o.bgra
  python3 $S/tools/make_sc88orig_panel.py --pro $A/sc88pro_panel.png gen/panel88p.bgra
  python3 $S/tools/make_sc88orig_sprites.py $A gen/sprites88o.bgra
  python3 $S/tools/make_sc8850_panel.py $A/sc8850_panel.png gen/panel8850.bgra
  python3 $S/tools/make_sc8850_sprites.py $A gen/sprites8850.bgra
  python3 $S/tools/make_sc8820_panel.py gen/panel8820p.bgra --base --pro
  python3 $S/tools/make_sc8820_panel.py gen/lit8820p.bgra --all-on --pro
  python3 $S/tools/make_scd70_panel.py gen/panel8820d.bgra --base
  python3 $S/tools/make_scd70_panel.py gen/lit8820d.bgra --all-on
  python3 $S/tools/make_la_panel.py gen/panelmt32.bgra --base
  python3 $S/tools/make_la_panel.py gen/litmt32.bgra --all-on
  python3 $S/tools/make_la_panel.py gen/panelcm32l.bgra --base --cm32l
  python3 $S/tools/make_la_panel.py gen/litcm32l.bgra --all-on --cm32l
  python3 $S/tools/make_la_panel.py gen/panelcm64.bgra --base --cm64
  python3 $S/tools/make_la_panel.py gen/litcm64.bgra --all-on --cm64
  python3 $S/tools/make_la_panel.py gen/glassmt32.bgra --glass
  python3 $S/tools/make_la_panel.py gen/namemt32v2.bgra --base --v2 --name
  BLOBS=""
  for b in panel55:panel55_mk1 panel55m2:panel55_mk2 sprites55:sprites55 panel88o:panel88o panel88p:panel88p \
           sprites88o:sprites88o panel8850:panel8850 sprites8850:sprites8850 panel8820p:panel8820p lit8820p:lit8820p \
           panel8820d:panel8820d lit8820d:lit8820d panelmt32:panelmt32 litmt32:litmt32 panelcm32l:panelcm32l \
           litcm32l:litcm32l panelcm64:panelcm64 litcm64:litcm64 glassmt32:glassmt32 namemt32v2:namemt32v2; do
    python3 $S/tools/gen_blob.py gen/m_${b%%:*}.cpp nk_${b%%:*} gen/${b##*:}.bgra; BLOBS="$BLOBS gen/m_${b%%:*}.cpp"
  done
  VER_STR=$(date +%Y.%m.%d); VER_NUM=$(date +%Y,%-m,%-d,0)
  sed -e "s/@NAME@/$N/g" -e "s/@FILE@/$F.dll/g" -e "s/@VER_STR@/$VER_STR/g" -e "s/@VER_NUM@/$VER_NUM/g" -e "s/@VENDOR@/Emu SC Multi P256/g" -e "s/@COMMENT@/Roland MT-32, SC-55, SC-88 and SC-8850 family emulation (88emu) in one plug-in./g" $S/src/vst2/version.rc.in > gen/ver_multi.rc
  RES=$(nk_res gen/ver_multi)
  $CXX -O3 -flto -std=c++23 -DNDEBUG -DNUKED_SC55_ENGINE_88PRO -DNUKED_SC55_MULTI -DNUKED_SC55_POLY_TARGET_VOICES=256 \
    -DNUKED_SC55_EMBED_ROMS -DNUKED_SC55_VST2_ID=0x534D4C54 \
    "-DNUKED_SC55_VST2_NAME=\"$N\"" "-DNUKED_SC55_DISPLAY_NAME=\"$N\"" \
    -ffunction-sections -fdata-sections -I$S/include -I$S/src -I. -Iinc -I$GM/source/ronaldo/88emu/88lib \
    $S/src/nuked-sc55/backend/*.cpp $S/src/nuked-sc55/common/*.cpp \
    $S/src/nuked_sc55.cpp $S/src/plugin.cpp $NK_PLAT_SRC \
    gen/roms_multi.cpp $BLOBS $RES resample.o sha.o $LIBW \
    -O3 -flto -shared -o "$O/$F.$NK_EXT" $NK_LINK $NK_STRIP \
    $NK_LIBS88 2>&1 | grep -E "error|undefined" | head -20
  nk_finish "$O" "$F"
}
