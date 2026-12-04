#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Nuked SC-55 / Emu SC-88 / SC-8820 / SC-8850 / MT-32 P256 - Plugin Builder

Creates the single-file plugins from the ROM-less templates in "templates" (without ROMs and
without space reserved for them; the script inserts the ROMs): CLAP + VST2 for Windows x64 from
"templates", CLAP for Linux x64 from "templates/linux-x64" and CLAP bundles for macOS from
"templates/macos-arm64" (Apple Silicon) or "templates/macos-x64" (Intel) (issue #112)
and your own ROM files in the "roms" folder (subfolders are searched as well,
filenames do not matter - identification is based on the contents via SHA-256).

  SC-55 v1.21        -> output/CLAP/Nuked-SC55_v121.clap, output/VST2/Nuked-SC55_v121.dll
  SC-55mk2 v1.01     -> output/.../Nuked-SC55_MkII.*   (always with CTF, see below)
  SC-88              -> output/.../Emu-SC88.*
  SC-88 Pro          -> output/.../Emu-SC88_Pro.*
  SC-8820            -> output/.../Emu-SC8820.*    (interface Basic / Pro in the SETUP menu)
  SC-8850            -> output/.../Emu-SC8850.*
  MT-32 / CM-32L     -> output/.../Emu-MT32.*      (MT-32 old, MT-32 new and CM-32L in one plugin,
                                                    device chosen in the SETUP menu; built when at
                                                    least one of the three ROM sets is complete)

  Emu-SC Multi       -> output/.../Emu-SC_Multi.*  (development branch, only with its template: MT-32 (1.x),
                                                    MT-32 (2.x), CM-32L, SC-55, SC-88 (Pro) and SC-8820 / SC-8850 in
                                                    one plugin, models without ROMs are left out)

Everything for which a complete ROM set is found will be built.
SC-55mk2: If only the original rom2 (512 KB) is available, the CTF patch (Capital Tone
Fallback) is applied during the build; the result is checked against the known CTF checksum.

Usage:  python p256_builder.py [--target windows|linux|macos-arm64|macos-x64]
        (Python 3.8 or newer, no additional packages)
        Without --target the plugins are built for the running system (Linux, macOS of the running
        architecture, otherwise Windows).
        Windows plugins: output/CLAP/<name>.clap and output/VST2/<name>.dll (the same file twice).
        Linux plugins:   output/CLAP/<name>.clap only.
        macOS plugins:   output/CLAP/<name>.clap only, a bundle folder (Contents/MacOS/<name>); the
                         code signature of the template is renewed after the ROMs are inserted.

Releases use the patcher (patcher.py), which runs these same functions; this script is kept
for development and for building from the repository.
"""
import base64
import hashlib
import os
import platform
import shutil
import struct
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROMS, TEMPLATES, OUTPUT = HERE / "roms", HERE / "templates", HERE / "output"
# Template folder per target system (issue #112). The release patcher carries only the templates of its own system,
# directly in its "templates" folder; the kind of plugin follows from the template file itself (PE, ELF or Mach-O).
TARGET_TEMPLATES = {"windows": TEMPLATES, "linux": TEMPLATES / "linux-x64",
                    "macos-arm64": TEMPLATES / "macos-arm64", "macos-x64": TEMPLATES / "macos-x64"}
MACHO_CPU = {0x0100000C: "macos-arm64", 0x01000007: "macos-x64"}   # CPU_TYPE_ARM64, CPU_TYPE_X86_64
MAGIC = b"NUKED-P256-ROMSLOT"

# Known ROM files (SHA-256 -> model, role)
KNOWN = {
    "7e1bacd1d7c62ed66e465ba05597dcd60dfc13fc23de0287fdbce6cf906c6544": ("v121", "rom1"),
    "effc6132d68f7e300aaef915ccdd08aba93606c22d23e580daf9ea6617913af1": ("v121", "rom2"),
    "5655509a531804f97ea2d7ef05b8fec20ebf46216b389a84c44169257a4d2007": ("v121", "wave1"),
    "c655b159792d999b90df9e4fa782cf56411ba1eaa0bb3ac2bdaf09e1391006b1": ("v121", "wave2"),
    "334b2d16be3c2362210fdbec1c866ad58badeb0f84fd9bf5d0ac599baf077cc2": ("v121", "wave3"),
    "8a1eb33c7599b746c0c50283e4349a1bb1773b5c0ec0e9661219bf6c067d2042": ("mk2", "rom1"),
    "10b3f09485a74bb014f1a940d5c67f380c7979b62891d540d788154c83f17430": ("mk2", "rom2"),       # with CTF
    "a4c9fd821059054c7e7681d61f49ce6f42ed2fe407a7ec1ba0dfdc9722582ce0": ("mk2", "rom2_orig"),  # without CTF
    "b0b5f865a403f7308b4be8d0ed3ba2ed1c22db881b8a8326769dea222f6431d8": ("mk2", "rom_sm"),
    "c6429e21b9b3a02fbd68ef0b2053668433bee0bccd537a71841bc70b8874243b": ("mk2", "wave1"),
    "5b753f6cef4cfc7fcafe1430fecbb94a739b874e55356246a46abe24097ee491": ("mk2", "wave2"),
    "875f561d009fba79296c745b02a83df91105346e292f575d16cf484a17b85be8": ("88", "control"),
    "4d8fbb7f089e500a5cdefcc45caaeeca3434eb2c67a3754b7a22d4b097e771e7": ("88", "wave0"),
    "c36f96c4a17a17eba668958efa95382c90f375b32fad28b7519a2f66c965debd": ("88", "wave1"),
    "be62816e655cf71244f7b06cbc06279ae424ba079a582b883c8840720e356d1e": ("88", "wave2"),
    "cd2ba0643fe22fcd5bb8121f27220f29966f146217fcda3bf206b9d80a26d86d": ("88", "wave3"),
    "efcdbe43f5810d34cb774edfdd4e785a7ce77f5646e94addcf2ee5a217e53234": ("88pro", "control"),
    "3c6a96298e0de126c885f7111c62c8cce6afe8e446d86f5d57624c9540506212": ("88pro", "wave0"),
    "42bcbba9506a667c26bed3ed02afb1f0c1d2c1a132af3f11ab439fd28aa16ae6": ("88pro", "wave1"),
    "db40d8624fceec5af4883dd2ff93c9a47acfdb3b7aed677a2eddb046db3a2a03": ("88pro", "wave2"),
    "dc5caf0841819fce6b9279af92b381a7211baa85822ef2bb1f9249296975ced0": ("8850", "internal"),
    "19e670a82eebe4ff8610aab8013470a749d31a029483ce9e46ade85acdff5aab": ("8850", "program"),
    "48eeceb4dbba45b66e0d3f3c325896bc7913ba19bdf61c4a0690ae6f936cd863": ("8850", "data"),
    "3cfac9db381527a4bc21033a297518c4122b0af392996b036bd38dbada4ba1e2": ("8850", "wave"),
    # the two 16 MiB chips of the wave ROM as separate files (sc8850_wave0.bin / sc8850_wave1.bin): the first one is
    # the same file as the SC-8820's wave 0 (34a8a0af...), only the second one is new
    "3bcbb370d537ff7a3d9732da93566192332878f8bbd4a9c6eec3b64af85805d7": ("8850", "wave1"),
    "7f3be975fc9ada3dee0c69e750380705b38aa814c3e68205dc35afba1ba113d6": ("8820", "internal"),  # CPU ROM R02015367 (SH7016 on-chip ROM)
    "934df22a9056426ce855a1a6361bab9b3fba762d736ad925d3a5742de3d6fd35": ("8820", "program"),   # 2000-11-28
    "34a8a0af36fe38cba9f442d17881cb96305ec905d5baa4cc819f10d8d4ec49f7": ("8820", "wave0"),
    "7284bf21923f966c78019a5d697c8a11bb82ff3bf7a1af95957397feb8dfc597": ("8820", "wave1"),
}
# MT-32 / CM-32L (LA boards, SHA-256 -> ("la", role)). Old MT-32 firmware: the two 32 KiB EPROMs
# (A = IC27, even addresses; B = IC26, odd addresses) or the combined 64 KiB image.
for _sha, _role in (
    ("a73a06c23ed38370e58a11fb1b86f7ea4c547061a60d7aa62bae446235fd2dff", "old 1.07"),
    ("967d2e3c782d87015b4a0b08348baf6bef9ad7fa7fb0d2e35d83b3158850bafd", "old 1.07 A"),
    ("f2889cdd5e8dce2989d0a63628480191eba50aa46e3ee349fcc4926045ebaf91", "old 1.07 B"),
    ("1942ad350727dad28f986f89f473e5fb86b17aabf9c9b91fd1382ad6767b83a6", "old 1.06"),
    ("17d9b8b65b92ed73a4608247858f3ffefe901934df4e14783993e49238cdc675", "old 1.06 A"),
    ("5be9dba23bebfe4b342d2b086ed5fddca1e7436eb4900b3e4e8fdd7064490c22", "old 1.06 B"),
    ("a476d2f8273c06ffba54f6c828eb8184b44d89a6aed38a26dfd9096a2c8cc11a", "old 1.05"),
    ("886433723e396c01efb5844d4edfa9caa419240a03dec2153f075048d79f3129", "old 1.05 A"),
    ("4d1a74c385abb7e2a1868c9ca1720702d1959ef60376b1f4aa3b9effac5a9c87", "old 1.05 B"),
    ("c0ea149eaadc48049572ec429e45f90ab1bb75f1ed07000c636fc0124b64da23", "old 1.04"),
    ("70fe51fef3ef16fac12f014f5c03e5cb69d9819d7568322459d9b08c675be78a", "old 1.04 A"),
    ("4ed69cdcb5a575f869f55f0751a14da7c9d31b3a6720b91c203ba7029d6cde84", "old 1.04 B"),
    ("c088c026ad99e13204ac4aa157052f443c52424cbd6394a82abd60bab4c34b91", "old Blue Ridge"),
    ("6416f335c596d853d6bb773fcdd2f575e291b57aa382092b375ba5bd1f3d8108", "old Blue Ridge A"),
    ("9da6e3f5f81915b4956ca4c9398589419b2b82d7a11ff8baae821e22566b85b2", "old Blue Ridge B"),
    ("9b16e6132fbc16e84ee74a21b3683ef60ffe6e7cbde12444e87586fbde99f7f1", "old M-9"),
    ("4b67dc6e09085b969efaf475f61fb0c5534bf78a8cfb8dbca6c1335442de9538", "old M-9 A"),
    ("d0121e2fb1fbd34ee23b56e11fdb811ebc1bd1f1c94ec3802653cc17dcd817d7", "old M-9 B"),
    ("a5339b966142dd2ca0e49b7c4cc1307510a753ea3331c85355706d306ac01d86", "new 2.04"),
    ("a1ee6ac3190bb94daeae1785b1c4b0f91dc1648880ecef0772df794f20673dfb", "new 2.07"),
    ("08d68695e5bff6bbcbb751d6e4453db9f5ead0b5f41e86480798a04376dfe090", "cm32l 1.02"),
    ("c8aea5fb1b28183523601bbc5fd7e2f48397c1cb26f8687d240333c2190e83e2", "cm32l 1.00"),  # LAPC-I 1.00
    ("d9164063f293410cf33f2f64cdcea6893b44723fe41938e07ec9aef58b406238", "R15449121"),   # PCM, both MT-32
    ("990d5bb6b6dd1ba74a009ee4712beb5cecc97b11ee63dfd78c26babd0f8e5b53", "R15179844"),   # = 1st half of it
    ("95f312aee6f359b844776c6a18d9e5ae728d295a1bd256b0a5339b58b3852899", "R15179845"),   # = 2nd half
    ("5ed28de779c05b35e456cc95bdd4f520ea1b8d3079c6809fd49ae061fee9f763", "R15179945"),   # CM-32L PCM extension
    ("0dc50190bb7ea3fb212c970346b771a511772b528801e7eda6d27efda8c40698", "R15449121+R15179945"),
    ("8ec50a524dde9c39479550ca204b5803ea4dce0bc668152983ad7f3914c2c63f", "R15179857"),   # reverb, old MT-32
    ("a4e146bfad60bdb47738b8b53292d16c612ef8edcfe710ee40ca69618421bd82", "R15179917"),   # reverb, new MT-32 + CM-32L
):
    KNOWN[_sha] = ("la", _role)
# CM-32P (the PCM half of the CM-64, issue #150): program 64 KiB and the three wave ROMs R15179970 / 71 / 72
for _sha, _role in (
    ("0e65ff79230b314ceb13688060ff6ae27db8c78e2674db277ecd9c7c9724db21", "cm32p program"),  # 1.00
    ("51eaac7ced70519d7f7c3461872c17614aa6dfdc88e7ab5a31ab488a6a1d449a", "cm32p wave0"),    # R15179970
    ("6072c44916bfd68eeacb5f7a2ea0e5f7d7e33ee2c4326c563c3bf55af9f03c73", "cm32p wave1"),    # R15179971
    ("3e5f6cc5ae5a18e69fac7170f30ef11b84280ece454c83b93d63b948fff9ac59", "cm32p wave2"),    # R15179972
    ("858cec49e1ccbc7e032480b6d04604cd2211635c10b9dee7c4a0af75e63796a0", "cm32p lcd"),      # LCD character ROM, not needed
):
    KNOWN[_sha] = ("la", _role)
# ROMs known only by MD5 (from 88emu's ROM registry): the earlier reconstruction of the SC-8820 CPU ROM
KNOWN_MD5 = {
    "b03dc0c554fae77bb1782da4ccfadfbd": ("8820", "internal"),
}
SIZES = {32768, 262144, 524288, 4096, 1048576, 2097152, 4194304, 8388608, 65536, 33554432, 131072, 16777216}
CTF_SHA = "10b3f09485a74bb014f1a940d5c67f380c7979b62891d540d788154c83f17430"
# CTF patch for SC-55mk2 v1.01 rom2: sections (u32 offset, u16 length, bytes), zlib, Base64
CTF_PATCH = "eNrl2HdPU1EYx/Fve2kLChVliowCRcsGLYoVKSEOXNHg3nvHhMS9qyYm7r0XKu4VY4y8CF+L8SV4vFwSa5oUiTGG3++vc899cvN88tybk1xcFt2YWHjwkUYGmWSTQy555FNAIUUEKKWCEJXUUEs9DTTSRDMRWojSRjvTmM4MZtLBLOYwjwV0spBFLGYJS1nGclayijWsZT0b2MgmtrCVbexgJ7voYjd72Ms+9nOAgxziMEc4yjGOE+MEJ3tMl3PhDGc5x3kucJFLXOYKV7nGdW5wk1vc5i73uM8DHvGYp/TwjOe85BWvecNb3vGeD3zkE5/pxW3x/e+6Zw/Ivdl2bx+Ym1OcTqq+46i7jfpJErU15NQPB6BOkVR7JNVeSbVPUe1PtUil31lgrrwYaTGBoFmnY6xVxlr30xoxO26ItvXd+UXaaXZC/CZdYaSrE0ljpjpA0vPKVLUzCOuLeOu3vq57SUs635IhNt8vRj1M8lseLqlOl1RnSKr9kuoRimp3pn0q22a/WZeRwFxum6v7zWFT14Gtbk2onv8n6ph5Whf/fNojJd/xUZLqLEl1tqQ6R1KdK6nOk1Tnx6nTjTpLQD1actYFkuoxkupCSXWRpLpYUl0iqQ7Yf6STqIOm6itx7vAg3ev+E3ep5LTLJNXlkuqgpLpCUj1WUj1OUh2SVFdKqqsk1dWS6hpJda2kuk5SXS+pbpBUN0qqx0uqJ0iqw5LqJkn1REn1JEl1s6R6sqQ6IqmeIqlukVRPlVS3SqqjimpXzDKNO3E5cTuxUiw7HideJz4nqU5+AJuF72A="

# Models: template, display name, (ROM slot in plugin, role)
MODELS = [
    # MT-32 / CM-32L: one ROM set per device (slot 0 = MT-32 old, 1 = MT-32 new, 2 = CM-32L), see la_sets()
    # slot 3 = CM-64 (CM-32P set; the CM-64 also needs the CM-32L set of slot 2), issue #150
    ("la", "Emu-MT32", "MT-32 / CM-32L / CM-64", [(0, "MT-32 old"), (1, "MT-32 new"), (2, "CM-32L"), (3, "CM-64")]),
    ("v121", "Nuked-SC55_v121", "SC-55 v1.21", [(0, "rom1"), (1, "rom2"), (3, "wave1"), (4, "wave2"), (5, "wave3")]),
    ("mk2", "Nuked-SC55_MkII", "SC-55mk2 v1.01 (CTF)", [(0, "rom1"), (1, "rom2"), (2, "rom_sm"), (3, "wave1"), (4, "wave2")]),
    ("88", "Emu-SC88", "SC-88", [(0, "control"), (1, "wave0"), (2, "wave1"), (3, "wave2"), (4, "wave3")]),
    ("88pro", "Emu-SC88_Pro", "SC-88 Pro", [(0, "control"), (1, "wave0"), (2, "wave1"), (3, "wave2")]),
    ("8820", "Emu-SC8820", "SC-8820", [(0, "internal"), (1, "program"), (2, "wave0"), (3, "wave1")]),
    ("8850", "Emu-SC8850", "SC-8850", [(0, "internal"), (1, "program"), (2, "data"), (3, "wave")]),
]
# Firmware per LA device, preferred first (the plugin shows the version it was built with)
LA_FIRMWARE = {
    "MT-32 old": ["old 1.07", "old 1.06", "old 1.05", "old 1.04", "old Blue Ridge", "old M-9"],
    "MT-32 new": ["new 2.04", "new 2.07"],
    "CM-32L": ["cm32l 1.02", "cm32l 1.00"],
}
LA_MAGIC = b"NKLA1\0\0\0"
CM32P_MAGIC = b"NKP32\0\0\0"
CM32P_PARTS = ("cm32p program", "cm32p wave0", "cm32p wave1", "cm32p wave2")


def apply_ctf(rom2: bytes) -> bytes:
    data, raw, p = bytearray(rom2), zlib.decompress(base64.b64decode(CTF_PATCH)), 0
    while p < len(raw):
        off, n = struct.unpack_from("<IH", raw, p)
        p += 6
        data[off:off + n] = raw[p:p + n]
        p += n
    return bytes(data)


class Joined:
    """Several ROM files that are stored back to back as one image (the SC-8850's wave ROM as two 16 MiB files).
    Quacks like the Path of a single file where the builder and the patcher need it (read_bytes, relative_to, str)."""

    def __init__(self, files):
        self.files = list(files)

    def read_bytes(self) -> bytes:
        return b"".join(f.read_bytes() for f in self.files)

    def relative_to(self, base) -> str:
        return " + ".join(str(f.relative_to(base)) for f in self.files)

    def __str__(self) -> str:
        return " + ".join(str(f) for f in self.files)


def join_8850_wave(key, have, found) -> None:
    """SC-8850: the wave ROM as one 32 MiB file, or as its two 16 MiB chips (wave 0 = the SC-8820's wave 0 file)."""
    if key == "8850" and have.get("wave") is None and ("8850", "wave1") in found and ("8820", "wave0") in found:
        have["wave"] = Joined([found[("8820", "wave0")], found[("8850", "wave1")]])


def walk_files(root: Path, skip=()):
    """All files below root, including linked directories (symlink/junctions), without loops.
    Directories whose resolved path is in skip are left out."""
    seen = {os.path.realpath(p) for p in skip}
    for dirpath, dirnames, filenames in os.walk(root, followlinks=True):
        real = os.path.realpath(dirpath)
        if real in seen:
            dirnames[:] = []
            continue
        seen.add(real)
        dirnames.sort()
        for name in sorted(filenames):
            yield Path(dirpath) / name


def scan_roms(root: Path = ROMS, skip=(), notes=None):
    """Known ROM files below root: {(model, role): path}.
    notes (optional list) receives (kind, file, text) for files that look like ROMs but were not accepted:
    kind "unreadable" (right size, cannot be read) or "unknown" (right size, .bin/.rom, checksum not known)."""
    found = {}
    for f in walk_files(root, skip):
        try:
            if not f.is_file() or f.stat().st_size not in SIZES:
                continue
        except OSError:
            continue
        try:
            data = f.read_bytes()
        except OSError as e:
            if notes is not None:
                notes.append(("unreadable", f, str(e)))
            continue
        key = KNOWN.get(hashlib.sha256(data).hexdigest()) or KNOWN_MD5.get(hashlib.md5(data).hexdigest())
        if key and key not in found:
            found[key] = f
        elif not key and notes is not None and f.suffix.lower() in (".bin", ".rom"):
            notes.append(("unknown", f, ""))
    return found


def note_lines(items, notes, limit=10):
    """Hint lines for scan notes. Unreadable files are always listed, unknown checksums only while a model
    is incomplete (a damaged ROM would otherwise just be 'missing'), at most `limit` of them."""
    lines = [f"[!!] {f.name}: cannot be read (cloud file not downloaded?): {text}"
             for kind, f, text in notes if kind == "unreadable"]
    unknown = [f for kind, f, _ in notes if kind == "unknown"]
    if unknown and any(it["missing"] for it in items):
        lines += [f"[!!] {f.name}: size fits a ROM, but the checksum is not known (damaged file or unknown version)"
                  for f in unknown[:limit]]
        if len(unknown) > limit:
            lines.append(f"[!!] ... and {len(unknown) - limit} more files with a ROM size and an unknown checksum")
    return lines


def lenient_output():
    """Console encodings without the characters of a path must not abort the output."""
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")


def template_capacity(template: bytes) -> int:
    """Size of the reserved ROM area of a template (0 if it cannot be located)."""
    pos = template.find(MAGIC)
    if pos < 0 or len(template) < pos + 240:
        return 0
    return struct.unpack_from("<4I", template, pos + 32)[1]


def fill_template(template: bytes, entries, name: str) -> bytes:
    pos = template.find(MAGIC)
    if pos < 0 or template.find(MAGIC, pos + 1) >= 0:
        raise ValueError("ROM area in template could not be located unambiguously")
    if len(template) < pos + 240:
        raise ValueError("template is damaged (truncated)")
    version, capacity, _, _ = struct.unpack_from("<4I", template, pos + 32)
    if version == 2:
        # compact template: the reserved ROM area has been removed -> insert it again
        template = template[:pos + 256] + bytes(capacity) + template[pos + 256:]
    elif version != 1:
        raise ValueError(f"unknown template version {version}")
    out = bytearray(template)
    data_at, offset, table = pos + 256, 0, b""
    for location, blob in entries:
        if offset + len(blob) > capacity:
            raise ValueError("ROM data is larger than the reserved area")
        out[data_at + offset:data_at + offset + len(blob)] = blob
        table += struct.pack("<4I", location, offset, len(blob), 0)
        offset += (len(blob) + 63) & ~63
    struct.pack_into("<4I", out, pos + 32, 1, capacity, len(entries), 1)
    out[pos + 48:pos + 48 + 128] = table.ljust(128, b"\0")
    out[pos + 176:pos + 240] = name.encode("ascii")[:63].ljust(64, b"\0")
    return bytes(out)


def la_sets(found):
    """MT-32 / CM-32L: per device (role) the best complete set ->
    {role: (version, control parts, wave parts, reverb)} and the missing pieces of the others."""
    sets, missing = {}, []

    def first(*names):
        for n in names:
            if ("la", n) in found:
                return [found[("la", n)]]
            if all(("la", p) in found for p in n.split("+")) and "+" in n:
                return [found[("la", p)] for p in n.split("+")]
        return None

    for role, firmwares in LA_FIRMWARE.items():
        control = version = None
        for fw in firmwares:
            if ("la", fw) in found:
                control, version = [found[("la", fw)]], fw
            elif ("la", fw + " A") in found and ("la", fw + " B") in found:
                control, version = [found[("la", fw + " A")], found[("la", fw + " B")]], fw
            if control:
                break
        if role == "CM-32L":
            wave, reverb = first("R15449121+R15179945"), first("R15179917")
            if wave is None and ("la", "R15179945") in found:
                pcm = first("R15449121", "R15179844+R15179845")
                wave = pcm + [found[("la", "R15179945")]] if pcm else None
        else:
            wave = first("R15449121", "R15179844+R15179845")
            reverb = first("R15179857" if role == "MT-32 old" else "R15179917")
        if control and wave and reverb:
            sets[role] = (version.split(" ", 1)[1], control, wave, reverb[0])
        else:
            missing += [f"{role} {what}" for what, ok in (("control", control), ("wave", wave), ("reverb", reverb))
                        if not ok]
    # CM-64: the CM-32L set plus the CM-32P (program + three waves); stored as (version, [the four CM-32P files])
    if all(("la", n) in found for n in CM32P_PARTS):
        if "CM-32L" in sets:
            sets["CM-64"] = (sets["CM-32L"][0], [found[("la", n)] for n in CM32P_PARTS])
        else:
            missing.append("CM-64 needs the CM-32L set")
    elif any(("la", n) in found for n in CM32P_PARTS):
        missing += [f"CM-64 {n}" for n in CM32P_PARTS if ("la", n) not in found]
    return sets, missing


def cm32p_blob(version, files) -> bytes:
    """The CM-32P set for the plugin (slot 3, CM-64): header (magic, version text of the CM-32L set, sizes of program
    and the three waves), then the four images. The CM-32L half comes from slot 2."""
    parts = [f.read_bytes() for f in files]
    head = CM32P_MAGIC + version.encode("ascii")[:15].ljust(16, b"\0") + struct.pack("<4I", *(len(x) for x in parts))
    return head + b"".join(parts)


def la_set_blob(role, entry) -> bytes:
    """The plugin blob of one device set of la_sets()."""
    return cm32p_blob(*entry) if role == "CM-64" else la_blob(*entry)


def la_blob(version, control, wave, reverb) -> bytes:
    """One LA device set for the plugin: header (magic, version text, sizes), control, wave, reverb.
    Two control files are the old MT-32's EPROM pair: A = even, B = odd addresses."""
    if len(control) == 2:
        a, b = control[0].read_bytes(), control[1].read_bytes()
        ctl = bytearray(len(a) + len(b))
        ctl[0::2], ctl[1::2] = a, b
        ctl = bytes(ctl)
    else:
        ctl = control[0].read_bytes()
    pcm = b"".join(p.read_bytes() for p in wave)
    rev = reverb.read_bytes()
    head = LA_MAGIC + version.encode("ascii")[:15].ljust(16, b"\0") + struct.pack("<4I", len(ctl), len(pcm), len(rev), 0)
    return head + ctl + pcm + rev


def verify_pe(data: bytes) -> None:
    """Raises ValueError unless data is a complete Windows PE file (all sections lie inside the file).
    Catches a template that was cut off after its header, which would otherwise give a broken plug-in."""
    bad = "template is damaged (not a complete Windows plug-in)"
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError(bad)
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise ValueError(bad)
    sections, opt_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    table, end = pe + 24 + opt_size, 0
    for i in range(sections):
        at = table + 40 * i
        if at + 40 > len(data):
            raise ValueError(bad)
        size, ptr = struct.unpack_from("<2I", data, at + 16)
        end = max(end, ptr + size)
    if end > len(data):
        raise ValueError(bad)


def verify_elf(data: bytes) -> None:
    """Raises ValueError unless data is a complete 64-bit little-endian x86-64 ELF shared object (program headers,
    section headers and the file contents of all segments lie inside the file)."""
    bad = "template is damaged (not a complete Linux plug-in)"
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise ValueError(bad)
    e_type, e_machine = struct.unpack_from("<2H", data, 16)
    if e_type != 3 or e_machine != 62:  # ET_DYN, EM_X86_64
        raise ValueError(bad)
    phoff, shoff = struct.unpack_from("<2Q", data, 32)
    phentsize, phnum, shentsize, shnum = struct.unpack_from("<4H", data, 54)
    if phoff + phentsize * phnum > len(data) or shoff + shentsize * shnum > len(data):
        raise ValueError(bad)
    for i in range(phnum):
        offset, _, _, filesz = struct.unpack_from("<4Q", data, phoff + phentsize * i + 8)
        if offset + filesz > len(data):
            raise ValueError(bad)


def macho_commands(data: bytes):
    """Load commands of a 64-bit little-endian Mach-O file: list of (cmd, offset). Raises ValueError if the file is
    not one or its header and load commands do not lie inside the file."""
    bad = "template is damaged (not a complete macOS plug-in)"
    if len(data) < 32 or data[:4] != b"\xcf\xfa\xed\xfe":
        raise ValueError(bad)
    ncmds, sizeofcmds = struct.unpack_from("<2I", data, 16)
    if 32 + sizeofcmds > len(data):
        raise ValueError(bad)
    cmds, at = [], 32
    for _ in range(ncmds):
        if at + 8 > 32 + sizeofcmds:
            raise ValueError(bad)
        cmd, size = struct.unpack_from("<2I", data, at)
        if size < 8:
            raise ValueError(bad)
        cmds.append((cmd, at))
        at += size
    return cmds


def verify_macho(data: bytes) -> None:
    """Raises ValueError unless data is a complete 64-bit Mach-O shared library of a known CPU (all segments and the
    code signature lie inside the file)."""
    bad = "template is damaged (not a complete macOS plug-in)"
    cmds = macho_commands(data)
    cpu, _, filetype = struct.unpack_from("<3I", data, 4)
    if cpu not in MACHO_CPU or filetype not in (6, 8):   # MH_DYLIB, MH_BUNDLE
        raise ValueError(bad)
    for cmd, at in cmds:
        if cmd == 0x19:                                   # LC_SEGMENT_64: fileoff, filesize
            fileoff, filesize = struct.unpack_from("<2Q", data, at + 40)
        elif cmd == 0x1D:                                 # LC_CODE_SIGNATURE: dataoff, datasize
            fileoff, filesize = struct.unpack_from("<2I", data, at + 8)
        else:
            continue
        if fileoff + filesize > len(data):
            raise ValueError(bad)


def macho_resign(data: bytes) -> bytes:
    """Renews the ad-hoc code signature of a Mach-O file after the ROMs were inserted: the page hashes of its code
    directory are computed again (Apple Silicon only loads code whose pages match the signature; the linker signed the
    template ad hoc). Files without a signature (Intel builds) are returned unchanged."""
    out = bytearray(data)
    for cmd, at in macho_commands(data):
        if cmd != 0x1D:
            continue
        dataoff, datasize = struct.unpack_from("<2I", data, at + 8)
        magic, _, count = struct.unpack_from(">3I", data, dataoff)
        if magic != 0xFADE0CC0:                           # embedded signature super blob
            raise ValueError("unknown code signature in the template")
        for i in range(count):
            slot, offset = struct.unpack_from(">2I", data, dataoff + 12 + 8 * i)
            cd = dataoff + offset
            if struct.unpack_from(">I", data, cd)[0] != 0xFADE0C02:   # only code directories carry page hashes
                continue
            hash_offset, _, _, n_code, code_limit = struct.unpack_from(">5I", data, cd + 16)
            hash_size, hash_type, _, page_log = struct.unpack_from(">4B", data, cd + 36)
            algo = {1: "sha1", 2: "sha256"}.get(hash_type)
            if algo is None or hash_size != hashlib.new(algo).digest_size or code_limit > dataoff:
                raise ValueError("unknown code signature in the template")
            page = 1 << page_log if page_log else code_limit
            for n in range(n_code):
                digest = hashlib.new(algo, data[n * page:min((n + 1) * page, code_limit)]).digest()
                out[cd + hash_offset + n * hash_size:cd + hash_offset + (n + 1) * hash_size] = digest
    return bytes(out)


def plugin_kind(data: bytes) -> str:
    """"windows" (PE: CLAP + VST2 in one file), "linux" (ELF: CLAP only) or "macos-arm64" / "macos-x64" (Mach-O: CLAP
    bundle only); the template decides."""
    if data[:4] == b"\x7fELF":
        return "linux"
    if data[:4] == b"\xcf\xfa\xed\xfe" and len(data) >= 8:
        return MACHO_CPU.get(struct.unpack_from("<I", data, 4)[0], "macos")
    return "windows"


def verify_plugin(data: bytes) -> str:
    """Checks a filled template as a complete plug-in of its kind and returns the kind (see plugin_kind)."""
    kind = plugin_kind(data)
    (verify_elf if kind == "linux" else verify_macho if kind.startswith("macos") else verify_pe)(data)
    return kind


def output_paths(kind: str, tpl_name: str, output: Path):
    """Files of one plug-in: Windows CLAP + VST2 (the same file twice), Linux CLAP only, macOS a CLAP bundle folder."""
    subs = (("CLAP", ".clap"),) if kind == "linux" or kind.startswith("macos") else (("CLAP", ".clap"), ("VST2", ".dll"))
    return tuple(output / sub / f"{tpl_name}{ext}" for sub, ext in subs)


def bundle_plist(name: str, title: str) -> bytes:
    """Info.plist of a macOS CLAP bundle (one identifier per plug-in file)."""
    ident = "net.nuked_sc55_poly_clap.bundle." + "".join(c if c.isalnum() else "-" for c in name.lower())
    keys = [("CFBundleDevelopmentRegion", "English"), ("CFBundleExecutable", name), ("CFBundleIdentifier", ident),
            ("CFBundleInfoDictionaryVersion", "6.0"), ("CFBundleName", name), ("CFBundleGetInfoString", title),
            ("CFBundlePackageType", "BNDL"), ("CFBundleShortVersionString", "1.0"), ("CFBundleSignature", "????"),
            ("CFBundleVersion", "1.0"), ("LSMinimumSystemVersion", "11.0")]
    body = "".join(f"\t<key>{k}</key>\n\t<string>{v}</string>\n" for k, v in keys)
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n'
            f'<plist version="1.0">\n<dict>\n{body}\t<key>NSHighResolutionCapable</key>\n\t<true/>\n</dict>\n</plist>\n'
            ).encode("utf-8")


def write_bundle(plugin: bytes, target: Path, name: str, title: str) -> None:
    """Writes a macOS CLAP bundle (<name>.clap/Contents/MacOS/<name>, Info.plist, PkgInfo). The new bundle is built
    next to the target first; the old one is replaced only when the new one is complete."""
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp, old = target.with_name(target.name + ".new"), target.with_name(target.name + ".old")
    for p in (tmp, old):
        if p.is_dir() and not p.is_symlink():
            shutil.rmtree(p)
        elif p.exists() or p.is_symlink():
            p.unlink()
    try:
        (tmp / "Contents" / "MacOS").mkdir(parents=True)
        (tmp / "Contents" / "Info.plist").write_bytes(bundle_plist(name, title))
        (tmp / "Contents" / "PkgInfo").write_bytes(b"BNDL????")
        exe = tmp / "Contents" / "MacOS" / name
        exe.write_bytes(plugin)
        exe.chmod(0o755)
        if target.exists() or target.is_symlink():
            os.replace(target, old)
        try:
            os.replace(tmp, target)
        except OSError:
            if old.exists():
                os.replace(old, target)
            raise
    except OSError as e:
        e.filename = str(target)
        shutil.rmtree(tmp, ignore_errors=True)
        raise
    if old.is_dir() and not old.is_symlink():
        shutil.rmtree(old, ignore_errors=True)
    elif old.exists():
        old.unlink()


def write_pair(plugin: bytes, targets):
    """Writes the same file to all targets so that either all of them are replaced or none (a failure leaves the old
    files untouched): first temporary files, then each old file is moved aside and the new one put in its place; on an
    error everything is rolled back."""
    temps, moved, created = [], [], []
    target = None
    try:
        for target in targets:
            target.parent.mkdir(parents=True, exist_ok=True)
            if target.exists() and not os.access(target, os.W_OK):   # write-protected file: refuse, as before
                raise PermissionError(13, "Permission denied", str(target))
            tmp = target.with_name(target.name + ".new")
            tmp.write_bytes(plugin)
            temps.append(tmp)
        for tmp, target in zip(temps, targets):
            if target.exists():
                old = target.with_name(target.name + ".old")
                try:
                    old.unlink()
                except OSError:
                    pass
                os.replace(target, old)
                moved.append((target, old))
            else:
                created.append(target)
            os.replace(tmp, target)
    except OSError as e:
        if target is not None:
            e.filename = str(target)                                # name the plug-in file, not a temporary name
        for t, old in reversed(moved):
            try:
                os.replace(old, t)
            except OSError:
                pass
        for t in created:
            try:
                t.unlink()
            except OSError:
                pass
        raise
    except BaseException:
        for t, old in reversed(moved):
            try:
                os.replace(old, t)
            except OSError:
                pass
        for t in created:
            try:
                t.unlink()
            except OSError:
                pass
        raise
    finally:
        for tmp in temps:
            try:
                tmp.unlink()
            except OSError:
                pass
    for _, old in moved:
        try:
            old.unlink()
        except OSError:
            pass  # a loaded old file may stay behind (Windows); it is removed by the next build


# Multi plug-in "Emu-SC Multi" (issue #142, development branch): one template, the MT-32 / CM-32L sets at locations
# 0..2 (la_blob) and one set per 88emu model family in a container (multi_blob) at a location of its own. Each family
# embeds only its preferred set (SC-55 v1.21 before the mkII, SC-88 Pro before the SC-88, SC-8850 before the SC-8820,
# MT-32 1.x before 2.x; the CM-32L is independent).
# Built only when the template is there (it is not part of a release yet): plan_multi() gives the model list item of
# the patcher, build_model() builds it.
MULTI_TEMPLATE, MULTI_TITLE = "Emu-SC_Multi", "Emu-SC Multi"
MULTI_MAGIC = b"NKMS1\0\0\0"
# location, then per candidate: model key, emu88 device id, (image location, role); for the SC-88 family the image
# locations are those of the single-model templates (MODELS); the SC-55 ones are emu88_set_sc55_rom_images' order
MULTI_FAMILIES = [
    (0x10, [("v121", 5, [(0, "rom1"), (1, "rom2"), (2, "wave1"), (3, "wave2"), (4, "wave3")]),
            ("mk2", 4, [(0, "rom1"), (1, "rom2"), (2, "wave1"), (3, "wave2")])]),
    (0x11, [("88pro", 2, None), ("88", 0, None)]),
    (0x12, [("8850", 3, None), ("8820", 13, None)]),
]


def multi_blob(device, images) -> bytes:
    """One model family set for the multi plug-in: magic, emu88 device id, image count, then per image
    (location, offset from the start of the blob, size, 0); the images follow, each at a multiple of 64 bytes."""
    head_size = (16 + 16 * len(images) + 63) & ~63
    table, data, offset = b"", b"", head_size
    for location, blob in images:
        table += struct.pack("<4I", location, offset, len(blob), 0)
        pad = ((len(blob) + 63) & ~63) - len(blob)
        data += blob + bytes(pad)
        offset += len(blob) + pad
    head = (MULTI_MAGIC + struct.pack("<2I", device, len(images)) + table).ljust(head_size, b"\0")
    return head + data


# Name of an entry of the plug-in's model list, as the plug-in shows it (NukedSc55::EntryName)
MULTI_NAMES = {"v121": "SC-55", "mk2": "SC-55mkII", "88pro": "SC-88 Pro", "88": "SC-88", "8850": "SC-8850",
               "8820": "SC-8820"}
MULTI_LA_NAMES = {"MT-32 old": "MT-32 (1.x)", "MT-32 new": "MT-32 (2.x)", "CM-32L": "CM-32L"}
MULTI_CM64 = "CM-64"  # replaces the CM-32L entry when the CM-32P set is there too (issue #150)


def multi_plan(found):
    """The multi plug-in: dict(sets=[(location, model key, device, [(image location, path)])], la=la_sets,
    models=[(entry name, first file)] in the order of the plug-in's model list, missing=[...], ctf);
    a family without a complete set is left out (and named in missing). ctf: the SC-55mkII is the entry and its
    original rom2 gets the CTF patch (as in the SC-55mk2 plug-in)."""
    sets, missing, ctf = [], [], False
    parts_of = {m[0]: m[3] for m in MODELS}
    for location, candidates in MULTI_FAMILIES:
        for key, device, parts in candidates:
            parts = parts or parts_of[key]
            have = {r: found.get((key, r)) for _, r in parts}
            join_8850_wave(key, have, found)
            if key == "mk2" and have.get("rom2") is None and found.get((key, "rom2_orig")):
                have["rom2"], ctf = found[(key, "rom2_orig")], True  # CTF is applied by build_multi
            if all(have.values()):
                sets.append((location, key, device, [(loc, have[r]) for loc, r in parts]))
                break
        else:
            missing.append("/".join(MULTI_NAMES[k] for k, _, _ in candidates))
    la, _ = la_sets(found)
    # one MT-32 entry only: the 1.x (old board) set wins, the 2.x (new board) set is the fallback (like SC-55 v1.21)
    if "MT-32 old" in la:
        la.pop("MT-32 new", None)
    # the CM-64 (CM-32L + CM-32P) takes the CM-32L's place in the list, like SC-88 Pro before SC-88
    models = [(MULTI_CM64 if r == "CM-32L" and "CM-64" in la else MULTI_LA_NAMES[r], la[r][1][0])
              for _, r in next(m[3] for m in MODELS if m[0] == "la") if r in la and r != "CM-64"]
    models += [(MULTI_NAMES[key], images[0][1]) for _, key, _, images in sets]
    if not la:
        missing.insert(0, "MT-32 / CM-32L")
    return dict(sets=sets, la=la, models=models, missing=missing, ctf=ctf and any(k == "mk2" for _, k, _, _ in sets))


def plan_multi(found, templates: Path = TEMPLATES):
    """The multi plug-in as an item of the model list (like plan(): key, file, title, parts, have, missing, ctf) when
    its template is there, else None. It is complete when at least one model has its ROMs (models without ROMs are
    left out of the plug-in); `models` names the ones it will hold."""
    if not (templates / f"{MULTI_TEMPLATE}.p256tpl").is_file():
        return None
    multi = multi_plan(found)
    names = [name for name, _ in multi["models"]]
    return dict(key="multi", file=MULTI_TEMPLATE, title=MULTI_TITLE, parts=[(i, n) for i, n in enumerate(names)],
                have=dict(multi["models"]) if names else {"": None}, ctf=multi["ctf"], multi=multi,
                models=names, missing=[] if names else ["MT-32 / CM-32L, SC-55, SC-88, SC-8850"])


MULTI_INI = """; Emu-SC_Multi.ini - optional settings of the Emu-SC Multi plug-in
;
; Keep this file next to Emu-SC_Multi.clap / Emu-SC_Multi.dll. It is only read, never written.
; A state saved by the host (project, preset) wins over this file.
; All lines below are examples with the default values: remove the ';' in front of a line to use it.
; A [section] (mt32_1, mt32_2, cm32l or cm64, sc55, sc88, sc88xx) applies only to that model.
; cm32l and cm64 are the same entry: it runs as the CM-64 when the CM-32L and CM-32P ROMs are both there, else as the CM-32L.

; Start model
; Options: mt32_1, mt32_2, cm32l (= cm64), sc55, sc88, sc88xx
; Default: the highest model for which ROMs are available (without ROMs for the chosen one too)
;model = sc88xx

; Maximum number of active units
; One unit = 24 voices (SC-55), 28 (SC-55mkII), 32 (MT-32 / CM-32L), 64 (CM-64, SC-88, SC-88 Pro, SC-8820), 128 (SC-8850)
; Range: MT-32 / CM-32L / CM-64: 1-2; SC-55: 1-11 (mkII: 1-10); SC-88 / SC-88 Pro / SC-8820: 1-4; SC-8850: 1-2
; Default: all units of the model (MT-32 / CM-32L / CM-64: 1)
;units = 2

; Volume in dB
; Range: -12 to +12 (Default: 0)
;gain = 0

; Tone map (the sound set the parts use); not for MT-32, CM-32L / CM-64 and SC-55
; SC-88:     0 = SC-55, 1 = SC-88 (default)
; SC-88 Pro: 0 = SC-55, 1 = SC-88, 2 = SC-88 Pro (default)
; SC-8820:   0 = SC-55, 1 = SC-88, 2 = SC-88 Pro, 3 = SC-8820 (default)
; SC-8850:   0 = SC-55, 1 = SC-88, 2 = SC-88 Pro, 3 = SC-8850 (default)
; A number that does not exist for a model is ignored: put map in the section of its model.
;map = 3

; Example: settings for one model only
;[sc55]
;units = 4
;gain = -1.5
"""


# Settings files of the single-model plug-ins (issue #155), the same format as MULTI_INI: model key -> (plug-in name,
# voices per unit, units, tone maps). Units: the range, all of them are the default (MT-32 / CM-32L / CM-64: 1).
# Tone maps: the names, the last one is the default; None: the model has none. The MT-32 plug-in alone also takes the
# start device (device=) and a section per device; the others hold one model and need neither.
PLUGIN_INI = {
    "la": ("Emu-MT32", "32 voices (MT-32 / CM-32L), 64 (CM-64)", 2, None),
    "v121": ("Nuked-SC55 v1.21", "24 voices", 11, None),
    "mk2": ("Nuked-SC55 MkII", "28 voices", 10, None),
    "88": ("Emu-SC88", "64 voices", 4, ("SC-55", "SC-88")),
    "88pro": ("Emu-SC88 Pro", "64 voices", 4, ("SC-55", "SC-88", "SC-88 Pro")),
    "8820": ("Emu-SC8820", "64 voices", 4, ("SC-55", "SC-88", "SC-88 Pro", "SC-8820")),
    "8850": ("Emu-SC8850", "128 voices", 2, ("SC-55", "SC-88", "SC-88 Pro", "SC-8850")),
}


def plugin_ini(key, file, windows=True):
    """Text of the settings file of a single-model plug-in (key and file name as in MODELS): every value line is a
    commented-out example with the default value. windows: the plug-in also exists as a VST2 .dll (Windows)."""
    name, per_unit, units, maps = PLUGIN_INI[key]
    la = key == "la"
    lines = [f"; {file}.ini - optional settings of the {name} plug-in",
             ";",
             f"; Keep this file next to {file}.clap{f' / {file}.dll' if windows else ''}. It is only read, never written.",
             "; A state saved by the host (project, preset) wins over this file.",
             "; All lines below are examples with the default values: remove the ';' in front of a line to use it."]
    if la:
        lines += ["; A [section] (mt32_1, mt32_2, cm32l, cm64) applies only to that device, when the plug-in starts with it.",
                  "",
                  "; Start device",
                  "; Options: mt32_1 (MT-32, old board, 1.x), mt32_2 (MT-32, new board, 2.x), cm32l (CM-32L), cm64 (CM-64)",
                  "; Default: cm64 (without its ROMs: cm32l, then mt32_2, then mt32_1); a device without ROMs is ignored",
                  ";device = cm64"]
    lines += ["",
              "; Maximum number of active units",
              f"; One unit = {per_unit}",
              f"; Range: 1-{units} (Default: {1 if la else units})",
              f";units = {1 if la else units}",
              "",
              "; Volume in dB",
              "; Range: -12 to +12 (Default: 0)",
              ";gain = 0"]
    if maps:
        lines += ["",
                  "; Tone map (the sound set the parts use)",
                  "; " + ", ".join(f"{i} = {m}" for i, m in enumerate(maps)) + f" (Default: {len(maps) - 1})",
                  f";map = {len(maps) - 1}"]
    if la:
        lines += ["",
                  "; Example: settings for one device only",
                  ";[mt32_1]",
                  ";units = 2",
                  ";gain = -1.5"]
    return "\n".join(lines) + "\n"


def ini_text(item, windows=True):
    """Settings file text of a model list item: the multi plug-in or a single-model plug-in."""
    return MULTI_INI if item["key"] == "multi" else plugin_ini(item["key"], item["file"], windows)


def write_ini(item, paths):
    """Writes the settings file of a built plug-in (ini_text: examples with the default values, all commented out) next
    to each of its plug-in files (paths of build_model); a file that already exists is never replaced. Returns the files
    created."""
    created, text = [], ini_text(item, any(p.suffix == ".dll" for p in paths))   # Linux / macOS: CLAP only
    for plugin in paths:
        ini = plugin.with_suffix(".ini")
        if not ini.exists():
            ini.write_text(text, encoding="utf-8", newline="\r\n")
            created.append(ini)
    return created


def build_multi(item, templates: Path = TEMPLATES, output: Path = OUTPUT):
    """Builds the multi plug-in from multi_plan() -> paths written, as build_model()."""
    tpl = templates / f"{MULTI_TEMPLATE}.p256tpl"
    if not tpl.is_file():
        raise ValueError(f"template missing ({tpl})")
    if not item["sets"] and not item["la"]:
        raise ValueError("no complete ROM set")
    la_parts = next(m[3] for m in MODELS if m[0] == "la")
    entries = [(location, la_set_blob(role, item["la"][role])) for location, role in la_parts if role in item["la"]]
    for location, key, device, images in item["sets"]:
        blobs = []
        for loc, path in images:
            blob = path.read_bytes()
            if key == "mk2" and loc == 1 and hashlib.sha256(blob).hexdigest() != CTF_SHA:  # rom2: CTF patch
                blob = apply_ctf(blob)
                if hashlib.sha256(blob).hexdigest() != CTF_SHA:
                    raise ValueError("CTF patch did not produce the expected checksum")
            blobs.append((loc, blob))
        entries.append((location, multi_blob(device, blobs)))
    plugin = fill_template(tpl.read_bytes(), entries, MULTI_TITLE)
    kind = verify_plugin(plugin)
    paths = output_paths(kind, MULTI_TEMPLATE, output)
    if kind.startswith("macos"):
        write_bundle(macho_resign(plugin), paths[0], MULTI_TEMPLATE, MULTI_TITLE)
    else:
        write_pair(plugin, paths)
    return paths


def plan(found):
    """Per model: what was found. List of dicts (key, file, title, parts, have, missing, ctf)."""
    result = []
    for key, tpl_name, title, parts in MODELS:
        if key == "la":
            sets, missing = la_sets(found)
            if sets:  # complete: the devices whose set was found
                parts = [(loc, r) for loc, r in parts if r in sets]
                have = {r: sets[r][1][0] for _, r in parts}
                missing = []
            else:
                have = {r: None for _, r in parts}
                if any(k[0] == "la" for k in found):
                    have[parts[0][1]] = next(p for k, p in found.items() if k[0] == "la")
            result.append(dict(key=key, file=tpl_name, title=title, parts=parts, have=have, ctf=False,
                               missing=missing, la=sets))
            continue
        roles = [r for _, r in parts]
        have = {r: found.get((key, r)) for r in roles}
        join_8850_wave(key, have, found)
        ctf = False
        if key == "mk2" and have["rom2"] is None and (key, "rom2_orig") in found:
            have["rom2"] = found[(key, "rom2_orig")]
            ctf = True
        result.append(dict(key=key, file=tpl_name, title=title, parts=parts, have=have, ctf=ctf,
                           missing=[r for r in roles if have[r] is None]))
    return result


def build_model(item, templates: Path = TEMPLATES, output: Path = OUTPUT):
    """Builds one complete model -> paths written: (clap, vst2) for Windows, (clap,) for Linux and macOS (a bundle
    folder). Raises ValueError on failure."""
    key, tpl_name, title, parts = item["key"], item["file"], item["title"], item["parts"]
    if key == "multi":
        return build_multi(item["multi"], templates, output)
    tpl = templates / f"{tpl_name}.p256tpl"
    if not tpl.is_file():
        raise ValueError(f"template missing ({tpl})")
    entries = []
    if key == "la":
        entries = [(location, la_set_blob(role, item["la"][role])) for location, role in parts]
        # a template made before the CM-64 (issue #150) has no room for its slot, nor the code for it: leave it out
        capacity = template_capacity(tpl.read_bytes())
        used = 0
        for location, blob in entries[:]:
            if used + len(blob) > capacity and location == 3:
                entries.remove((location, blob))
                print(f"Note: {title}: the template has no room for the CM-64, built without it.")
            used += (len(blob) + 63) & ~63
    for location, role in ([] if key == "la" else parts):
        blob = item["have"][role].read_bytes()
        if key == "mk2" and role == "rom2" and hashlib.sha256(blob).hexdigest() != CTF_SHA:
            blob = apply_ctf(blob)
            if hashlib.sha256(blob).hexdigest() != CTF_SHA:
                raise ValueError("CTF patch did not produce the expected checksum")
        entries.append((location, blob))
    plugin = fill_template(tpl.read_bytes(), entries, title)
    kind = verify_plugin(plugin)
    paths = output_paths(kind, tpl_name, output)
    if kind.startswith("macos"):
        write_bundle(macho_resign(plugin), paths[0], tpl_name, title)
    else:
        write_pair(plugin, paths)
    return paths


def main() -> int:
    lenient_output()
    target = "linux" if sys.platform.startswith("linux") else "windows"
    if sys.platform == "darwin":
        target = "macos-arm64" if platform.machine() == "arm64" else "macos-x64"
    if "--target" in sys.argv[1:]:
        at = sys.argv.index("--target")
        target = sys.argv[at + 1] if at + 1 < len(sys.argv) else ""
        if target not in TARGET_TEMPLATES:
            print("--target needs 'windows', 'linux', 'macos-arm64' or 'macos-x64'")
            return 1
    templates = TARGET_TEMPLATES[target]
    print("Nuked SC-55 / Emu SC-88 / SC-8820 / SC-8850 / MT-32 P256 - Plugin Builder\n")
    if not ROMS.is_dir():
        print(f"Folder missing: {ROMS}\n-> Put your ROM files there (subfolders are allowed).")
        return 1
    if (HERE / "Nuked-SC55.clap").exists():
        print("Note: Nuked-SC55.clap is not required (the P256 functions are newer code,\n"
              "      the original file cannot be patched for this purpose). The build is created from 'templates'.\n")
    built = 0
    notes = []
    found = scan_roms(notes=notes)
    items = plan(found)
    for line in note_lines(items, notes):
        print(line)
    for item in items:
        title, tpl_name = item["title"], item["file"]
        if item["missing"]:
            if any(item["have"].values()):
                print(f"[--] {title}: incomplete, missing: {', '.join(item['missing'])}")
            else:
                print(f"[--] {title}: no ROMs found")
            continue
        try:
            paths = build_model(item, templates)
        except Exception as e:  # a failure of one model must not stop the others
            print(f"[!!] {title}: {e if isinstance(e, (ValueError, OSError)) else f'{type(e).__name__}: {e}'}")
            continue
        ctf_note = " (CTF patch will be applied)" if item["ctf"] else ""
        print(f"[ok] {title}{ctf_note}: {', '.join(p.relative_to(HERE).as_posix() for p in paths)}")
        for _, role in item["parts"]:
            print(f"       {role:8} <- {item['have'][role].relative_to(HERE)}")
        built += 1
    multi = plan_multi(found, templates)  # development template (issue #142)
    if multi:
        if multi["missing"]:
            print(f"[--] {MULTI_TITLE}: no ROMs found")
        else:
            try:
                paths = build_model(multi, templates)
                ctf_note = " (CTF patch will be applied)" if multi["ctf"] else ""
                print(f"[ok] {MULTI_TITLE}{ctf_note}: {', '.join(p.relative_to(HERE).as_posix() for p in paths)}")
                for name, path in multi["multi"]["models"]:
                    print(f"       {name:12} <- {path.relative_to(HERE)}")
                if multi["multi"]["missing"]:
                    print(f"       without: {', '.join(multi['multi']['missing'])}")
                built += 1
            except Exception as e:
                print(f"[!!] {MULTI_TITLE}: {e if isinstance(e, (ValueError, OSError)) else f'{type(e).__name__}: {e}'}")
    print(f"\n{built} plugin(s) created." if built else "\nNo plugin created.")
    return 0 if built else 2


if __name__ == "__main__":
    sys.exit(main())