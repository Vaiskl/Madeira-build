# Subliminal (UE 5.8.4): 512 MB Binned3 pool experiment

**Status, 17 December 2026: complete and approved for Experimental IPA #1.** Every allocator
reference is verified, and all 12 folded-constant hits are disassembled and ruled out. The patch
is the 11 sites, unchanged. Not yet pushed or built, because this session had no GitHub write
access; `push_and_build.sh` in the kit does both. Not tested on a device. The `[binned3-512]` loader now lists one build
(`Subliminal-Win64-Shipping.exe`, TimeDateStamp `0x44e7c5fb`) with 11 sites read from the probe v2
report of that executable. The change is opt-in (`ue-binned3-512 = 1` in Subliminal's game config).
It was not pushed because this session had no GitHub write access.

## Fixed points (do not change)

| Item | Value |
|---|---|
| Repository | https://github.com/Vaiskl/Madeira |
| Working baseline | `codex/pr-build-baseline` @ `3e57110b5c79850f6ccbaefb1ec12c3ee96dceba` (Build #6, Dreamcore on iPad Air M4 / iPadOS 27.3) |
| Experimental branch | `codex/subliminal-ue58-experiment`, remote head still `3e57110…` on 17 Dec 2026 (checked with `git ls-remote`) |
| Baseline CI run | https://github.com/Vaiskl/Madeira/actions/runs/50006776582 |

## The problem

`Subliminal-Win64-Shipping.exe` (Steam 2300840, UE 5.8.4) asks for a reservation of
`0xc00000000` bytes (48 GB) with `MEM_TOP_DOWN|MEM_RESERVE` and `PAGE_NOACCESS`.
The request fails with `STATUS_NO_MEMORY` (`c0000017`). After FEX maps its permanent
band at `0x7c00000000–0x8000000000` (16 GB), the largest free gap is 32 GB.

UE5's `FMallocBinned3` reserves 48 pools × 1 GB. Epic's build option
`USE_512MB_MAX_MEMORY_PER_BLOCK_SIZE` gives 48 × 512 MB = 24 GB, which fits.
The game was built without that option, so the layout has to be changed in its code.

## What the other UE 5.8 title showed (willfaust/Madeira#667)

These facts are from another game. **None of its offsets or counts apply here.**

- If only the reservation is shrunk, the game still commits at base + 44 GB, which is outside
  the shorter reservation (`c0000019`).
- In that build the stride is `1 << bsr(0x7fffffff)` (1 GB). The total is `lea r,[x+x*2]; shl r,4`,
  which is 48 × stride.
- The working fix changed every `mov r, 0x7fffffff` that feeds the stride computation to
  `0x3fffffff`, in arena init, alloc, commit, pointer → pool and free (12 sites in that build).
  If the two free-path sites are missed, the game asserts "Attempt to free an unrecognized
  small block".
- **Correction to the earlier handoff.** The author's final `shl r,3 → shl r,4` edits undo their
  own earlier `4 → 3` experiment. The unmodified executable already has `shl r,4`.
  Compared with the original file, the net change appears to be the constants alone: the total
  follows the stride automatically. The issue text does not state this outright, so it is an
  inference. It must be checked for Subliminal. Do not plan any `shl` change until the
  disassembly shows one is needed.

## Validation of the kit's probe (v1)

The two included tests pass (`python3 -m unittest`, 2 OK). On crafted inputs, v1 has these defects:

| # | Input | v1 result | Why it matters |
|---|---|---|---|
| 1 | `mov r12d,0x7fffffff`, 140 bytes of nop padding, `bsr rax,r12` | no BSR flagged | #667 warns that padding separates the free-path constants from their BSR. Those sites would be missed. |
| 2 | `cmp ecx,0x7fffffff`, then an unrelated `bsr edx,eax` | BSR flagged | It matches `0F BD` anywhere and ignores the register, so false positives result. |
| 3 | `C7 F8 imm32` | "possible mov r/m32" | Only ModRM `C0–C7` is `mov reg,imm32`. |
| 4 | `lea rdx,[rax+rax*2]; shl rdx,4` (unmodified shape) | 0 shift candidates | It scans for `shl r,3`, which is the author's own patched state, not the original. |

v1 also has no build identity (TimeDateStamp, SizeOfImage), no function bounds, no relocation
information and no anchor to Binned3 code. Its output is unbounded: it lists every `shl r,3`
in the executable with context. The kit's own fixture (`mov r12d,…; bsr eax,eax`) is not a
real stride site, because the BSR does not read r12.

## Probe v2 (in the kit, not in this repository)

`subliminal_allocator_probe_v2.py` uses only the Python standard library and is read-only. It reports:

- build identity and the full section table;
- whether the image has a `.bind` section. A SteamStub DRM wrapper encrypts `.text` on disk, so
  on-disk scans find nothing, and a load-time patch would see ciphertext and be refused by the hash guard;
- anchors: `MallocBinned3` strings and every RIP-relative LEA that references them, with the
  containing `.pdata` function;
- stride candidates: `mov reg,0x7fffffff` followed, inside the same function and within 256 bytes,
  by a BSR or LZCNT whose **source** is that register (padding allowed);
- total candidates: `lea r,[x+x*2]` followed by `shl r,imm`;
- hints of folded constants (`0x40000000`, `0x3fffffff`, `0xC00000000`, `shr/shl r64,30`) in the
  functions of interest, so a build where the compiler folded `FloorLog2` is noticed;
- relocations inside each function of interest;
- a bounded hex dump of each function of interest (1 MiB total cap), for disassembly elsewhere.

Tests: 11 pass. The tests cover v1's four cases, decoys, a `movabs` low dword, a BSR in the
next function, the dump cap, a PE without `.pdata`, and `.bind` detection.
On 150 MB of synthetic `.text` it runs in 1.8 s, against 4.6 s for v1.

## Where a runtime patch goes in Madeira

`map_image_into_view` (`build/ntdll-unix/virtual_ios.c`), right after `ios_fft_arena_patch`
(ml1299). By that point:

- relocations have been applied;
- the image protections are not yet set;
- the eager JIT-pool copy has not been made;
- code pages are private copy-on-write, so the file on disk is never written.

ml1299 (Final Fantasy Tactics' 64 GB arena) and the Social Club helper patch (`[sc-rph]`) already
use this point and pattern: identity check, exact or SHA-256 verified bytes, then writes into the view.

Other facts checked:

- **FEX code caching:** `EnableCodeCachingWIP` defaults to false, cache loading is a `TODO` in
  `ImageTracker.cpp`, and nothing in Madeira enables it. FEX translates the patched bytes.
- **`MADEIRA_X64_IMAGE_NOCOPY`:** the emulator runs the view itself, which is patched before it runs.
- **Reserve size:** `ios_oversize_reserve` (ml1298) applies only at 64 GB and above (`IOS_OVERSIZE_MIN`).
  A 24 GB reserve takes the normal path, as it did for #667 (`granted=24576 MB ok=1`).
- **CI caches:** neither `virtual_ios.c` nor `ConfigCatalog.generated.swift` appears in any
  `hashFiles` cache key in `.github/workflows/build.yml`. Changing them rebuilds no dependency cache.

## Analysis of Subliminal's executable

Source: the probe v2 report of `Subliminal-Win64-Shipping.exe`:

- file SHA-256 `011957ce1fcc21c5571817c4fc796c391bbb3cee9f692a4d9088426b9ba55d10`, 196,189,184 bytes;
- TimeDateStamp `0x44e7c5fb`, SizeOfImage `0xbf47000`;
- `.text` at RVA `0x1000`, VirtualSize `0x888848c`, raw size `0x8888600`;
- no `.bind` section, so no SteamStub wrapper.

The report itself is private and is not committed. All 12 function dumps were disassembled
(capstone 5.0.7). None of them contains a base relocation.

- **Arena base global:** RVA `0xB14B3C0`. The constructor stores it at `0x131b8ea`.
  The functions that read it are `0x131e6a0`, `0x131ed50`, `0x131fe90`, `0x132095b` and `0x1320ec0`.
  Every one of them derives the stride from `1 << bsr(0x7fffffff)`, and no stride or shift is
  stored anywhere.
- **Constructor `0x131b7b0`:**
  - stride = `1 << bsr(0x7fffffff)`, which is `0x40000000`;
  - the reserve size is `lea rdx,[rax+rax*2]; shl rdx,4` = 48 × stride, passed to `0x14969d0` and
    stored at `this+0x1a00`;
  - the same stride sizes every pool's block count and bit tree, in a 12 × 4 unrolled loop and then
    a 48-iteration loop.

  The total therefore halves with the stride, and **no `shl` changes**. With `0x3fffffff`:
  `bsr` = 29, stride = `0x20000000`, reserve = `0x600000000` (24 GB).

The 11 sites. Each one is `mov r32, 0x7fffffff` → `0x3fffffff`; only the top byte of the
immediate changes from `7f` to `3f`.

| RVA | Bytes | Role (from disassembly) |
|---|---|---|
| `0x131b88a` | `41 bc ff ff ff 7f` | init: reserve size; first pass of the pool loop |
| `0x131b9e3` | `41 bc ff ff ff 7f` | init: per-pool block counts (r12 reloaded in the loop) |
| `0x131bc72` | `b8 ff ff ff 7f` | init: block count of the 4th unrolled pool |
| `0x131bdd0` | `b8 ff ff ff 7f` | init: per-pool bit trees |
| `0x131e663` | `b8 ff ff ff 7f` | free: leaf `0x131e660` (no `.pdata`), `(p - base) >> shift`, tail-jumps to `0x131e970` |
| `0x131e6f0` | `ba ff ff ff 7f` | free bundles: `(p - base) >> shift` and pool base |
| `0x131ed6d` | `41 bb ff ff ff 7f` | allocation size: `(p - base) >> shift`, `< 48` |
| `0x13200f6` | `b8 ff ff ff 7f` | alloc: `base + stride * pool` |
| `0x132093c` | `b8 ff ff ff 7f` | commit: `base + stride * pool` |
| `0x132099f` | `b8 ff ff ff 7f` | commit: committed-size check |
| `0x1320ed2` | `b8 ff ff ff 7f` | realloc: `(p - base) >> shift`, `< 48` |

Rejected candidates:

- `0x242e301` and `0x7e1a11a` are int32 clamps: rax is overwritten before the `bsr`.
- `0x2295120` is far from the Binned3 code; its `bsr` is 196 bytes later, on a different value.

None of the three references the arena globals.

**Completeness (xref probe report, same file SHA-256).**

- **Arena base `0xB14B3C0`:** the whole executable has exactly 10 RIP-relative references to it.
  - Two are in the constructor: one stores the base, the other is the `cmp` on the r12 path.
  - The other eight are in the leaf, free-bundles (2), allocation size, alloc, commit (2) and realloc.
  - Every one of those computes its shift or stride from a patched site in the same function.
- **Instance `0xB14B3B8`:** written only by the constructor.
- **Leaf `0x131e660–0x131e695`:** disassembled in full. It is `mov r9,rcx; mov eax,0x7fffffff;
  bsr; …; sub r8,[base]; shr r8,cl; jmp 0x131e970`, which is pointer → pool on the free path.
  It is now verified by the SHA-256 of all 0x35 bytes.
- **Callee `0x131e970`:** receives the pool index. It neither reads the base nor contains the stride
  idiom.
- **The Binned3 cluster (`0x1310000–0x1340000`):** has no `shr` or `shl r64,30` and no `0x3fffffff`.
- **Folded-constant hits (xref probe v1.1; all 18 dumps disassembled):**
  - The 12 `00 00 00 40` hits in 10 functions are **all false positives**. Each is the trailing
    zero bytes of one instruction followed by the `0x40` REX prefix of the next.
  - The trailing bytes come from: displacement `0x80`/`0x8c`/`0xa0` (5 hits), a multi-byte `nop` (4),
    a `jmp`/`je` rel32 (2), `mov eax,1` (1) and `mov qword [rbx+0x48],0` (1).
  - The REX prefixes belong to `mov byte [..],dil`, `test bpl,…`, `movzx …,dil/bpl` and similar.
  - No instruction in the 18 functions has an operand of `0x40000000` or `0x3fffffff`, or a shift by 30.
  - `0x1330a80` ends in a switch table at `0x1331430` that a linear disassembler reads as data; its
    hit lies before the table.
  - No change to the patch is needed.

**Verification of the entry.** The entry is generated from the report by a script.

- The table lint passes.
- A local end-to-end check rebuilt a sparse 0xbf47000-byte image from the report's bytes at their
  RVAs and ran the production C functions with the production table:
  - exactly 11 bytes changed (`7f → 3f`);
  - with one byte flipped inside the constructor, the patch was refused and nothing changed.

That check uses the private report, so it is not in the repository.

## The prepared change (local branch, not pushed)

`[binned3-512]` in `virtual_ios.c`, read through the madeira.cfg key **`ue-binned3-512`**
(default 0; set it only in Subliminal's own game config). The patch is applied only when all of these hold:

1. the switch is on (read once per process; when it is off nothing else runs);
2. the file name, `TimeDateStamp`, `SizeOfImage` and code-section RVA, VirtualSize and
   SizeOfRawData match an entry of `ios_b3_builds`;
3. every listed range has the expected SHA-256, every site lies inside a range, the sites do not
   overlap, and each site holds its exact original bytes;
4. the image has no JIT-pool copy yet;
5. every page that holds a site can be made writable. All pages are made writable before any byte
   is written, so the patch is written completely or not at all.

Each refusal is logged as `[binned3-512] … not patched, <reason> (rva …)`. Success logs the site
count and the expected reserve (`0x600000000` instead of `0xc00000000`).
The change does not alter `NtAllocateVirtualMemory`, and it never touches the FEX band or
anything outside the image view.

`tests/host/check-binned3-512.py`:

- **Static checks:** one call site, after ml1299 and before the protections and the pool copy;
  default off; no allocation, mapping or file I/O in the patch code; the catalog entry exists.
- **Table lint:** this also applies to future entries. Lower-case `.exe`, identity complete, sites
  inside ranges with no overlap, only the trailing immediate changes, the reserve exactly halves
  and is at most 32 GB, no duplicate identity.
- **Compiled harness** of the production functions against a synthetic two-page image. The "off"
  and "on" modes run in separate processes. The harness checks Dreamcore and another executable,
  a DLL, the wrong stamp, size, section geometry or machine, a hash mismatch, a site that already
  differs, an existing or unmapped pool copy, a page that cannot be made writable, an exact
  success, and a refused second patch.
- **Mutation check:** writing inside the mprotect loop, removing the pool-copy check and skipping
  the hash compare are each caught.

All 290 host tests were run on the baseline and on the change (Linux container). The 289 existing
tests give the same pass/fail result on both; 54 of them fail on both because they need
macOS, Xcode or Swift. The new test passes.

## Exactly what is needed next

1. **Done:** the 12 folded-constant hits are disassembled and ruled out (see above). This was
   the earlier step: On Windows, put
   `subliminal_xref_probe.py` next to `subliminal_allocator_probe_v2.py` and run:
   `py -3 .\subliminal_xref_probe.py "<path>\Subliminal-Win64-Shipping.exe" --out .\subliminal_xref_report.json`.
   Then share the JSON privately.
   (v1.1 dumps every function that contains a folded hit).
   - **Expected:** none of the hits feeds a pool size, a pool address or a pointer → pool shift
     (for example float `2.0f`, an API flag, or a size limit unrelated to the arena).
   - **Anything else** is a site the table is missing. Add it before building.
2. **Push and build** (needs write access; `push_and_build.sh` in the kit does these steps with checks):
   ```
   git checkout codex/subliminal-ue58-experiment      # must still be at 3e57110
   git am 0001-*.patch 0002-*.patch
   python3 tests/host/check-binned3-512.py           # PASS
   git push origin codex/subliminal-ue58-experiment   # this branch does not trigger CI
   gh workflow run build.yml --ref codex/subliminal-ue58-experiment   # the one manual build
   ```
   Record the SHA, run URL, artifact and expiry.
3. **On the device:**
   - **Subliminal**, with `ue-binned3-512 = 1` in its game config only:
     - expect `[binned3-512] Subliminal-Win64-Shipping.exe (UE 5.8.4) at …: 11 sites written`;
     - then a reserve of `0x600000000` that succeeds, where `0xc00000000` failed before;
     - no `c0000019` commit outside it, and no "unrecognized small block" or "unrecognized pointer"
       assert.

     A `not patched, <reason>` line means the guard refused: wrong build, or bytes differ.
     Record the next blocking error, if any.
   - **Dreamcore**, with the key unset: no `[binned3-512]` line, and startup the same as Build #6.
   - Keep Build #6 installed or restorable.

**Risks still open:**

- each size class gets only 512 MB of address space, so a size class that grows past that fails;
- a Steam update changes `TimeDateStamp`, and the patch then turns itself off and logs why
  (`another build`); the sites must then be read again from the new executable;
- shipping builds may ignore `-binnedmalloc2`; it is worth one cheap try, but do not rely on it.

## Game updates: relocation (`ue-binned3-512-relocate`, default 1)

Build #12 on device: Subliminal had been updated (TimeDateStamp `0xf73b4415`, SizeOfImage `0xbf77000`),
so the verified entry correctly refused and the 48 GB reserve failed again (`c0000017`).

With `ue-binned3-512 = 1` and an executable of the listed name whose TimeDateStamp or SizeOfImage
differs, the 11 sites are searched for in the new build's executable sections as one rigid pattern:
every site's exact original instruction bytes at its original distance from the first site
(span `0x564d` bytes). The moved sites are patched only when that pattern occurs **exactly once**.
None, two or more matches patch nothing and log up to 96 candidates
(`mov r32,0x7fffffff` followed within 256 bytes by `bsr`/`lzcnt` of that register) with 48 bytes of
context each, from which the new build's own verified entry can be written. The listed build with
changed bytes (same TimeDateStamp and SizeOfImage) is never searched. The pool-copy guard and the
all-pages-writable-first write are the same as for the verified build.

Tested in `tests/host/check-binned3-512.py` (reloc harness): a moved pattern found once gets exactly
its 5 sites; switch off, one site changed, two copies of the pattern, or an existing pool copy each
leave the image untouched.

## Build #15 on device: patched, then "unrecognized small block"

The relocation found the 11 sites at +2144 bytes (rigid pattern, once) and wrote them. The arena
reserve became `0x600000000` (24 GB) and was granted at `0x7600000000`. The game then stopped:
`FMallocBinned3 Attempt to free an unrecognized small block 0000007660031BA0` (MallocBinned3.cpp:337).
At 512 MB pools that pointer is pool 3 + `0x31BA0`; at 1 GB pools it would be pool 1 + `0x20031BA0`.
Allocation used the new stride; one step of the free path did not. The free leaf passes the pool
index to `0x131e970`, which neither reads the arena base nor contains the stride idiom: the shape of
an inlined `ptr & ~(1 GB - 1)`, i.e. `and r64, 0xffffffffc0000000`, which no probe searched for.

`ue-binned3-512-masks` (default 1): inside the listed ranges (moved with the sites, ±0x400) every
1 GB mask (`and r64, imm32 0xc0000000`, `and rax`, movabs `0xffffffffc0000000`), `and r, 0x3fffffff`,
and `shl`/`shr r64, 30` is logged and rewritten to its 512 MB form. `ue-binned3-512-dump` (default 1)
writes the same window to the log as hex (`[b3-dump]`), so the functions can be disassembled off the
device if something else remains.

## Build #16 on device: the 12th site

`masks: 0` (no 1 GB mask or shift by 30 in the allocator), and the same "unrecognized small block".
The `[b3-dump]` of the relocated build (0x131bc10..0x1321c3a, after the 11 writes) has exactly one
`0x7fffffff` left: `ba ff ff ff 7f` at `0x131f18d` (verified build `0x131e92d`), inside the
free-bundles function `0x131e6a0`. That function loads `edx = 0x7fffffff` before its loop (site
`0x131e6f0`) and reloads it at the bottom of the loop before jumping back to the `bsr` at the top. The
probe only took a constant that a `bsr` *follows*, so it missed the reload: the first block of a
freed bundle went to the 512 MB pool, every later one to the 1 GB pool. Added as the 12th site; it
lies inside the verified range `0x131e6a0+0x2c7`, and the rigid relocation pattern now spans it.

## Any UE 5 game: `[binned3-auto]` (build #19, on by default)

Every UE 5.4+ game that uses FMallocBinned3 asks for the same 48 GB arena, and it never fits here
(the largest free run is 32 GB), so the 512 MB layout is now applied to any 64-bit executable that
is not handled by the verified table above (`ue-binned3-auto`, default 1; 0 turns it off).

The scan in `ios_b3_auto_find` needs no per-game table:

1. the UTF-16 string `FMallocBinned3 Attempt to free an unrecognized small block` in a data
   section (no string: not UE 5's allocator, nothing happens and nothing is logged);
2. its RIP-relative `lea` references in the code, all in one section and within 128 KB;
3. within ±24 KB of them, every `mov r32, 0x7fffffff` (`B8+r`, `41 B8+r`) whose register is the
   source of a `bsr`/`lzcnt` within 1 KB before it (a loop reload, like Subliminal's 12th site) or
   256 bytes after it (`1 << bsr(0x7fffffff)`, the stride idiom);
4. nothing is written unless 6 to 32 sites qualify and no `mov r64, imm32` of the constant feeds a
   bsr in that window, so a layout the scan does not understand is left whole.

Checked against Subliminal's own allocator code (the build #16 dump with the 11 written sites put
back to `0x7fffffff`): the scan finds exactly the 12 verified sites, including the loop reload the
original probe missed, and nothing else. On the dump as build #16 left it (11 already at 512 MB) it
refuses. The synthetic harness in `tests/host/check-binned3-512.py` (`auto`) covers the other
outcomes. Not yet run on a device; look for `[binned3-auto] … stride sites written` in the log.

## Build #19 on device, and what build #20 changes

Build #19 with `pool-split = 1` and `env.MADEIRA_X64_IMAGE_NOCOPY = 1`: all 12 sites written, the
24 GB arena granted at `0x7600000000`, no "unrecognized small block". Subliminal reaches its menu
and plays (about 30 FPS at 944x656, High preset).

Rendering: of about 1,400 graphics pipelines, three failed, all of them UE's volume voxelization
(`VoxelizeVS`/`VoxelizeGS`, a geometry-shader pipeline): `VS(gs): converted library has no function
'VoxelizeVS'`, then the geometry shader dropped, Metal refusing the plain pipeline ("vertex shader's
return type is void") and every draw of it skipped (~15,000 per session). The converter had returned
only the object-stage variant, `VoxelizeVS.dxil_irconverter_object_shader`, which is exactly what
winemetal builds the geometry pipeline from. Build #20 accepts that variant
(`[madeira-d3d12] … exists only as its object-stage variant`).

Stutter: 500 pipelines built at first draw took 13.4 s on the render thread (27 ms each, one
hitch apiece). `pso-async = 1` builds them on a background thread instead.
