#!/usr/bin/env python3
"""PCM/float wg_transform (build/ntdll-unix/wg_transform_pcm_ios.c, pcmt) on the host's libswresample.

Extracts winegstreamer_unixlib_ios.c's audio helpers (format_tag, channel_mask,
layout_from_mask, ...) so the real code runs, and checks: f32 48k -> s16 44.1k
(frame count, amplitude, pts), stereo -> 5.1 extensible, 24-bit both ways,
not-accepting while output waits, frame-whole reads, flush, output type get/set,
and the refusals (WMA, 12-bit, MADEIRA_WG_PCM=0). Also checks resampledmo (the
CLSID Media Foundation's topology loader creates) ships in the farm.
"""
import json, os, re, subprocess, sys, tempfile, shutil
from pathlib import Path

R = Path(__file__).resolve().parents[2]
H = R / "tests/host/wg-pcm"
farm = (R / "build/wine-pe/farm-modules.txt").read_text().split()
assert "resampledmo" in farm, "resampledmo missing from farm-modules.txt"
assert "arm64ec-windows/resampledmo.dll" in (R / "tools/build/runtime-components.json").read_text(), "resampledmo.dll not required"
src = (R / "build/ntdll-unix/winegstreamer_unixlib_ios.c").read_text()
assert '#include "wg_transform_pcm_ios.c"' in src and "return pcmt_create( params );" in src, "pcmt not wired in"
for fn in ("destroy", "get_output_type", "set_output_type", "push_data", "read_data", "get_status", "drain", "flush"):
    assert f"pcmt_{fn}(" in src.split("the unix call entries")[1], f"pcmt_{fn} not dispatched"
print("ok   resampledmo in the farm and required; pcmt wired into every wg_transform entry")

if shutil.which("pkg-config") is None or subprocess.run(["pkg-config", "--exists", "libswresample"]).returncode:
    print("note: host libswresample missing (apt install libswresample-dev); conversion checks skipped"); print("PASS"); sys.exit(0)

def grab(start, end_pat=r"\n}\n"):
    i = src.index(start); j = re.compile(end_pat).search(src, i).end()
    return src[i:j]
helpers = "\n".join([
    grab("static const GUID madeira_MFMediaType_Audio", r";\n"),
    grab("static BOOL madeira_subtype_tag("),
    grab("static const WAVEFORMATEX *audio_format("),
    grab("static UINT format_tag("),
    grab("static UINT32 channel_mask("),
    grab("static void layout_from_mask("),
])
with tempfile.TemporaryDirectory() as t:
    (Path(t) / "helpers.inc").write_text(helpers)
    exe = Path(t) / "pcmt"
    flags = subprocess.run(["pkg-config", "--cflags", "--libs", "libswresample", "libavutil"], capture_output=True, text=True, check=True).stdout.split()
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wno-unused-function", "-fsanitize=address,undefined",
                    "-I", t, "-I", str(R / "build/ntdll-unix"), "-I", str(H), str(H / "pcmt-test.c"), "-o", str(exe),
                    "-lpthread", "-lm"] + flags, check=True)
    env = {k: v for k, v in os.environ.items() if k != "MADEIRA_WG_PCM"}
    out = subprocess.run([str(exe)], capture_output=True, text=True, env=env)
    for line in out.stdout.splitlines():
        if line.startswith(("ok", "FAIL")): print(line)
    if out.returncode != 0 or "PASS" not in out.stdout:
        print(out.stderr[-3000:]); print("FAILED"); sys.exit(1)
print("PASS")
