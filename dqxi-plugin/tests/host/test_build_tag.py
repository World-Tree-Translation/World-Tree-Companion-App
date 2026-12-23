"""Plugin build tag parser (sources/build_tag.c) against the kit's encoder (dqxikit/formats/build_tag.py).

Compiles the pure parser with a host gcc (MSYS2 ucrt64 by default, or $HOST_CC) and feeds it slots
made by the kit: every field must come back as the kit wrote it; zero = absent; every one-byte
mutation = invalid. Run: python dqxi-plugin/tests/host/test_build_tag.py  (exit code 0 = all good).
Needs the translation kit next to dqxi-app-plugin (../dqxi-translation-kit)."""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PLUGIN = os.path.dirname(os.path.dirname(HERE))
KIT = os.path.normpath(os.path.join(PLUGIN, "..", "..", "dqxi-translation-kit"))
CC = os.environ.get("HOST_CC", r"C:\msys64\ucrt64\bin\gcc.exe" if os.name == "nt" else "gcc")
sys.path.insert(0, KIT)
from dqxikit.formats import build_tag as BT  # noqa: E402

FP = {"code_patch": {"file": "code.ips", "size": 11762, "sha256": "872c0cc2" + "ab" * 28},
      "romfs": {"files": 926, "bytes": 72113150, "list_sha256": "5a7e6a1e" + "cd" * 28}}


def main():
    work = tempfile.mkdtemp(prefix="bt_host_")
    exe = os.path.join(work, "bt.exe")
    env = dict(os.environ)
    if os.name == "nt":
        env["PATH"] = os.path.dirname(CC) + os.pathsep + env.get("PATH", "")
    subprocess.run([CC, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DBUILD_TAG_HOST",
                    "-I", os.path.join(HERE, "shim"), "-I", os.path.join(PLUGIN, "includes"),
                    os.path.join(PLUGIN, "sources", "build_tag.c"), os.path.join(HERE, "build_tag_driver.c"),
                    "-o", exe], check=True, env=env)
    cases, expect = [], []
    # last field: the label the plugin prints ("b41", or "v1" / "v1.2" for public versions)
    for lang, build, variant, test, version in (
            ("en", 41, "layerfs", False, None), ("fr", 7, "cia", True, None),
            ("en", 4294967295, "cia", False, None), ("abcd", 0, "layerfs", True, None),
            ("en", 0, "layerfs", False, (1, 0)), ("en", 0, "cia", True, (1, 2)),
            ("en", 0, "cia", False, (65535, 65535))):
        raw = BT.encode(lang, build, variant, FP, test=test, version=version)
        tag = BT.decode(raw)
        cases.append(raw)
        expect.append("OK %s %d %s %d %d %d %d %s %s %s" % (
            lang, tag["build"], variant, int(test), FP["romfs"]["files"], FP["romfs"]["bytes"],
            FP["code_patch"]["size"], FP["romfs"]["list_sha256"], FP["code_patch"]["sha256"], BT.label(tag)))
    cases.append(bytes(BT.TAG_LEN))
    expect.append("ABSENT")
    good = BT.encode("en", 41, "cia", FP)
    for pos in range(BT.TAG_LEN):
        for bit in (0x01, 0x80):
            bad = bytearray(good)
            bad[pos] ^= bit
            cases.append(bytes(bad))
            expect.append("INVALID")
    out = subprocess.run([exe], input="".join(c.hex() + "\n" for c in cases), capture_output=True,
                         text=True, check=True, env=env).stdout.splitlines()
    errors = [(i, e, g) for i, (e, g) in enumerate(zip(expect, out)) if e != g]
    if len(out) != len(expect):
        errors.append(("count", len(expect), len(out)))
    # the kit decodes what the plugin accepts, and refuses what it refuses
    for raw, e in zip(cases, expect):
        try:
            d = BT.decode(raw)
            k = "ABSENT" if d is None else "OK"
        except BT.BuildTagError:
            k = "INVALID"
        if k != e.split()[0]:
            errors.append(("kit", raw.hex()[:24], k))
    for err in errors[:10]:
        print("FAIL", err)
    print("%d cases, %d failures" % (len(cases), len(errors)))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
