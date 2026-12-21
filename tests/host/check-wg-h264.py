#!/usr/bin/env python3
"""H.264 wg_transform (build/ntdll-unix/wg_transform_h264_ios.c) on a stub decoder.

Compiles the transform on the host with tests/host/wg-h264's minimal types and a
stub backend in place of VideoToolbox, and checks: Annex-B split and in-band
SPS/PPS -> avcC, NAL re-packing, reorder holding by profile, presentation-order
output, the 16-aligned stream change and output type, NV12/I420 copies,
drain/flush, the too-small sample, the decoder probe and MADEIRA_WG_H264=0.
Also checks that msmpeg2vdec (the CLSID Unreal creates) ships in the farm.
"""
import json, os, subprocess, sys, tempfile
from pathlib import Path

R = Path(__file__).resolve().parents[2]
H = R / "tests/host/wg-h264"

farm = (R / "build/wine-pe/farm-modules.txt").read_text().split()
assert "msmpeg2vdec" in farm, "msmpeg2vdec missing from farm-modules.txt"
req = json.loads((R / "tools/build/runtime-components.json").read_text())
assert "arm64ec-windows/msmpeg2vdec.dll" in json.dumps(req), "msmpeg2vdec.dll not required"
src = (R / "build/ntdll-unix/winegstreamer_unixlib_ios.c").read_text()
assert '#include "wg_transform_h264_ios.c"' in src and "h264t_create( params )" in src, "transform not wired in"
print("ok   msmpeg2vdec in the farm and required; h264t wired into the winegstreamer unix calls")

with tempfile.TemporaryDirectory() as t:
    exe = Path(t) / "h264t"
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wno-unused-function", "-fsanitize=address,undefined",
                    "-I", str(R / "build/ntdll-unix"), "-I", str(H), str(H / "h264t-test.c"), "-o", str(exe),
                    "-lpthread"], check=True)
    env = {k: v for k, v in os.environ.items() if k != "MADEIRA_WG_H264"}
    out = subprocess.run([str(exe)], capture_output=True, text=True, env=env)
    for line in out.stdout.splitlines():
        if line.startswith(("ok", "FAIL")): print(line)
    if out.returncode != 0 or "PASS" not in out.stdout:
        print(out.stderr[-2000:]); print("FAILED"); sys.exit(1)
print("PASS")
