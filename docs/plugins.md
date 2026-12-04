# Plug-in reference

Plug-in names and IDs, the plug-in state and the configuration options. Part of the [documentation index](../README.md#documentation).

## The plug-ins

| Display name | File name (`.clap` / `.dll`) | Core | CLAP ID | VST2 ID | Default max voices |
| --- | --- | --- | --- | --- | --- |
| Emu-MT32 | `Emu-MT32` | 88emu | `net.nuked_sc55_poly_clap.mt32` | `MT32` (0x4D543332) | 32 (of 64) |
| Nuked-SC55 v1.21 | `Nuked-SC55_v121` | Nuked SC-55 | `net.nuked_sc55_poly_clap.sc55_v1_21` | `S5P3` (0x53355033) | 264 |
| Nuked-SC55 MkII | `Nuked-SC55_MkII` | Nuked SC-55 | `net.nuked_sc55_poly_clap.sc55mk2_v1_01` | `S5PM` (0x5335504D) | 280 |
| Emu-SC88 | `Emu-SC88` | 88emu | `net.nuked_sc55_poly_clap.sc88` | `S888` (0x53383838) | 256 |
| Emu-SC88 Pro | `Emu-SC88_Pro` | 88emu | `net.nuked_sc55_poly_clap.sc88pro` | `S8PP` (0x53385050) | 256 |
| Emu-SC8820 | `Emu-SC8820` | 88emu | `net.nuked_sc55_poly_clap.sc8820` | `S820` (0x53383230) | 256 |
| Emu-SC8850 | `Emu-SC8850` | 88emu | `net.nuked_sc55_poly_clap.sc8850` | `S885` (0x53383835) | 256 |
| Emu-SC Multi | `Emu-SC_Multi` | 88emu | `net.nuked_sc55_poly_clap.multi` | `SMLT` (0x534D4C54) | 64 (MT-32 / CM-32L) / 256 (others), see [Models](models.md#multi-plug-in-emu-sc-multi) |

- The file names contain no spaces or dots (some hosts and drivers dislike them); the display names in the host stay "Nuked-SC55 v1.21", "Nuked-SC55 MkII" and "Emu-SC88 Pro". The SC-55 models keep the name "Nuked" (Nuked core); all models on the 88emu core are named "Emu" (since issue #79; before: "Nuked-SC88" etc., same plug-in IDs).
- Both formats are the **same file** with two entry points (`clap_entry` and `VSTPluginMain`). The builder writes it twice, once as `.clap` and once as `.dll`.
- **macOS (issue #112):** a CLAP bundle folder (`<name>.clap/Contents/MacOS/<name>`) with a Mach-O for arm64 or x86_64 (no fat binary; each macOS patcher builds its own architecture), signed ad hoc, macOS 11 or newer; no VST2; the same editor as on Windows (Cocoa, native SETUP menu); same CLAP IDs as on Windows and Linux.
- **Linux (issue #112):** a native ELF shared object that exports only `clap_entry` (no VST2; the editor is an X11 window and needs libX11); same CLAP IDs, so projects move between Windows and Linux. libstdc++ and libgcc are linked in; it needs glibc 2.35 or newer.
- Category: instrument/synth; flags: editor, replacing, program chunks. VST2 vendor `Emu MT-32 P256` (MT-32 / CM-32L), `Nuked SC-55 P256` (SC-55; SC-88 and SC-88 Pro: `Emu SC-88 P256`, SC-8820: `Emu SC-8820 P256`, SC-8850: `Emu SC-8850 P256`).
- The IDs of the plug-ins never changed since the first version, so projects stay compatible. Hosts may show a new vendor after a rescan.
- Windows version info: product name, description and internal name are the display name; file and product version are the build date (`2026.10.07` is stored as `2026,10,7,0` numerically, which Windows shows as `2026.10.7.0`).
- A DLL with ROMs is large: about 12 MB for the MT-32 / CM-32L / CM-64 (4.1 MB ROMs for all four devices, 4 MB panel graphics), about 14 MB for the SC-88 (8.5 MB ROMs), about 27 MB for the SC-88 Pro (21 MB ROMs, 1 MB panel graphics), about 35 MB for the SC-8820 (26 MB ROMs, 4 MB panel graphics for both interfaces), about 42 MB for the SC-8850 (35 MB ROMs).

---

## Settings and plug-in state

The DLL **never writes files**. The only state is the plug-in state, saved by the host in the CLAP `state` extension or as a VST2 chunk (opcodes 23/24). A change in the menu is reported to the host (CLAP `state.mark_dirty`, VST2 `audioMasterUpdateDisplay`). The state is a short ASCII string:

```
NSC55P1 max_voices=<n> gain=<-120..120> dev=<0..3>                      MT-32 (dev: 0 MT-32 old, 1 MT-32 new, 2 CM-32L, 3 CM-64)
NSC55P1 max_voices=<n> gain=<-120..120>                                 SC-55 plug-ins (gain in 0.1 dB)
NSC55P1 max_voices=<n> map=<0..1> gain=<-120..120> smode=<0..1>          SC-88 (map: 0 SC-55, 1 SC-88)
NSC55P1 max_voices=<n> map=<0..2> gain=<-120..120> pnote=<0..127> smode=<0..1>    SC-88 Pro
NSC55P1 max_voices=<n> map=<0..3> gain=<-120..120> style=<1..2>         SC-8820 (map: INST MAP, 0 SC-55 ... 3 SC-8820; style: 1 SC-8820, 2 SC-D70)
NSC55P1 max_voices=<n> gain=<-120..120>                                 SC-8850
```

`smode` = last system mode chosen in the SETUP menu (0 = Mode 1, 1 = Mode 2). It is only the mark in the menu: loading a state sends nothing, and the start-up stays as before (SC-55 / SC-55mkII: GS reset at boot, 88emu devices: factory state without a reset).

A new plug-in instance starts with the maximum number of voices (MT-32 / CM-32L: 32, CM-64: 64, one unit like the device). Old chunks without `map=` start with the SC-88 Pro map (before Issue #20: SC-88); chunks with `map=` keep their map. Whether a particular host or driver keeps the chunk is up to the host; if it does not, the plug-in starts with the maximum each time, which is harmless.

---

## Configuration (environment variables)

All of these are optional.

| Variable | Meaning |
| --- | --- |
| `NUKED_SC55_POLY_VOICES` | number of voices at load time (overrides the build-time target) |
| `NUKED_SC55_POLY_DYNAMIC=0` | all instances stay awake (no sleeping) |
| `NUKED_SC55_POLY_MIN_ACTIVE` | minimum number of awake instances (default 1) |
| `NUKED_SC55_MK2_ROMSET` | force a SC-55mk2 ROM set (external ROMs only) |
| `SOUNDCANVAS_ROM_PATH` | directories with ROM folders (external ROMs only; the OS path separator is the delimiter) |
| `NUKED_SC55_NO_WARMER=1` | test switch: no background synchronisation |
| `NUKED_SC55_NO_CLONE=1` | test switch (SC-55): every unit boots itself |
| `NUKED_SC55_NO_BGBOOT=1` | test switch (88emu models): all units boot inside the activation, also on machines with fewer cores than units (the default there is the background boot) |
| `NUKED_SC55_NO_DISPPACE=1` | test switch: display SysEx to all units, unpaced (old behaviour) |

### Configuration file of the plug-ins (issues #142 and #155)

Every plug-in reads an optional text file next to the plug-in file: the plug-in file's name with `.ini` (`Nuked-SC55_v121.ini`, `Emu-SC88_Pro.ini`, `Emu-MT32.ini`, `Emu-SC_Multi.ini`, ...; a renamed copy reads its own file). It is only read, never written, and meant for hosts and drivers without a plug-in window (games with CLAP / VST2 MIDI drivers such as Woof! or DOSBox Staging setups): it sets the start values of the plug-in. Without the file nothing changes. The patcher can write a template of the file for each plug-in it builds (all lines commented out, with the defaults and the ranges of that plug-in), see [The patcher](patcher.md#the-patcher). On macOS the file sits next to the `.clap` bundle (`Emu-SC88.clap` -> `Emu-SC88.ini`); the templates written on Linux and macOS name only the `.clap` file.

**Single-model plug-ins** (issue #155) take the same keys as the multi plug-in below, without `model` and sections; the MT-32 plug-in has `device` (start device) and a section per device:

| Plug-in | Keys | `units` (voices per unit, default) | `map` |
| --- | --- | --- | --- |
| Nuked-SC55 v1.21 | `units`, `gain` | 1 to 11 (24 voices, all) | none |
| Nuked-SC55 MkII | `units`, `gain` | 1 to 10 (28 voices, all) | none |
| Emu-SC88 | `units`, `gain`, `map` | 1 to 4 (64 voices, all) | 0 = SC-55, 1 = SC-88 (default) |
| Emu-SC88 Pro | `units`, `gain`, `map` | 1 to 4 (64 voices, all) | 0 = SC-55, 1 = SC-88, 2 = SC-88 Pro (default) |
| Emu-SC8820 | `units`, `gain`, `map` | 1 to 4 (64 voices, all) | 0 = SC-55, 1 = SC-88, 2 = SC-88 Pro, 3 = SC-8820 (default) |
| Emu-SC8850 | `units`, `gain`, `map` | 1 to 2 (128 voices, all) | 0 = SC-55, 1 = SC-88, 2 = SC-88 Pro, 3 = SC-8850 (default) |
| Emu-MT32 | `device`, `units`, `gain`, sections | 1 to 2 (32 voices, CM-64: 64; 1 unit) | none |

- **Emu-MT32:** `device` is the start device (`mt32_1` = MT-32 old board 1.x, `mt32_2` = MT-32 new board 2.x, `cm32l`, `cm64`; default as without the file: the CM-64, without its ROMs the CM-32L, then MT-32 (new), then MT-32 (old); a device without ROMs is ignored). A section `[mt32_1]`, `[mt32_2]`, `[cm32l]` or `[cm64]` holds `units` and `gain` for that device and wins over the general lines; it applies when the plug-in starts with that device. A device switch in SETUP (or with a click on the name) keeps the current values, as before. Unlike the multi plug-in, `cm32l` and `cm64` are two devices here.
- **Order:** a state saved by the host wins: the plug-in applies the INI when it is created, and a state the host loads afterwards (project, preset) replaces the values. A state of an older version without `map=` leaves the INI's tone map in place.
- `map` and sections are ignored (and logged) where the plug-in has none.

**Emu-SC Multi** reads **`Emu-SC_Multi.ini`**: it chooses the start model and the start values of each model.

```ini
; Emu-SC_Multi.ini ('#' also starts a comment)
model = sc55      ; start model: mt32_1, mt32_2, cm32l (= cm64), sc55, sc88, sc88xx
units = 2         ; maximum number of active units (clamped to what the model allows)
gain = -2.5       ; GAIN in dB (-12 ... +12, decimal point)
map = 2           ; tone map number as in the state (SC-88: 0..1, SC-88 Pro: 0..2, SC-8850 / SC-8820: 0..3)

[sc55]            ; a section is one model (same keys as above, except model) and wins over the lines above
units = 2
```

- **Order:** a state saved by the host wins over the INI, which wins over the defaults. A model that has no saved settings (a new instance, or a state without a line for that model) takes the INI values when it is started, also after a switch with the Model list. The start model of the INI is used only when no state chooses one; without ROMs for it the highest model starts.
- **`units`** is the number of units that may be awake at most. One unit holds a fixed number of voices that differs per model, so the same number means different polyphony:

  | Entry | Voices per unit | `units` | Voices at the maximum | Default (no `units`) |
  | --- | --- | --- | --- | --- |
  | `mt32_1`, `mt32_2`, `cm32l` | 32 | 1 to 2 | 32 to 64 | 1 unit (32 voices, like the device) |
  | `cm32l` / `cm64` as CM-64 (CM-32L and CM-32P ROMs) | 64 | 1 to 2 | 64 to 128 | 1 unit (64 voices, like the device) |
  | `sc55` (v1.21) | 24 | 1 to 11 | 24 to 264 | all (11) |
  | `sc55` (only mkII ROMs) | 28 | 1 to 10 | 28 to 280 | all (10) |
  | `sc88` (SC-88 Pro, else SC-88) | 64 | 1 to 4 | 64 to 256 | all (4) |
  | `sc88xx` as SC-8850 | 128 | 1 to 2 | 128 to 256 | all (2) |
  | `sc88xx` as SC-8820 (only without SC-8850 ROMs) | 64 | 1 to 4 | 64 to 256 | all (4) |

  Higher values are limited to the maximum. There is deliberately no `voices` key.
- **`cm64`** is another name for the `cm32l` entry (as a start model and as a `[cm64]` section; the state key stays `cm32l`): the entry runs as the CM-64 when the CM-32L and CM-32P ROMs are both there, otherwise as the CM-32L. A `[cm32l]` and a `[cm64]` section are the same section.
- Keys and model names are case-insensitive. Invalid values, unknown keys and sections are ignored (and logged); `map` is ignored by models without a tone map. There is deliberately no environment variable for the model; `NUKED_SC55_POLY_VOICES` (see above) still sets the polyphony target at load time.

Build-time options (CMake cache variable or compiler define):

| Option | Meaning |
| --- | --- |
| `NUKED_SC55_POLY_TARGET_VOICES` | polyphony target (default 128 in CMake, 256 in the shipped builds) |
| `NUKED_SC55_ONLY_MODEL=<0..11>` | single-model build: 0 = v1.00, 1 = v1.10, 2 = v1.20, 3 = v1.21, 4 = v2.00, 5 = mk2 v1.01, 6 = SC-88 Pro, 7 = SC-8850, 8 = SC-88, 9 = SC-8820, 10 = MT-32 / CM-32L, 11 = SC-55 on 88emu (development variant, issue #142) |
| `NUKED_SC55_DEVICE_55E` | with `NUKED_SC55_ENGINE_88PRO`: the SC-55 / SC-55mk2 on the 88emu SC-55 board instead of the Nuked core (see [Models](models.md#sc-55-engine-88emu-development-variant)) |
| `NUKED_SC55_ENGINE_88PRO` | use the 88emu engine |
| `NUKED_SC55_MULTI` | with `NUKED_SC55_ENGINE_88PRO`: the multi plug-in "Emu-SC Multi" (`net.nuked_sc55_poly_clap.multi`), all 88emu models in one plug-in, switched at run time, four note ports (development state of issue #142; see [Models](models.md#multi-plug-in-emu-sc-multi)) |
| `NUKED_SC55_EMBED_ROMS` | embedded ROMs (with a source from `tools/gen_embedded_roms.py`) |
| `NUKED_SC55_DISPLAY_NAME`, `NUKED_SC55_VST2_NAME`, `NUKED_SC55_VST2_ID` | names and VST2 unique ID |
