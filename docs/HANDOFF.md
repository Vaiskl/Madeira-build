# Handoff for AI assistants (and people) working on this fork

Read this before changing anything. It is the shared context for any AI tool
(Claude, ChatGPT/Codex, Gemini, Copilot ...) working on Sam's Madeira fork.
`AGENTS.md`, `CLAUDE.md` and `GEMINI.md` in the repo root all point here.
Last updated: 21 December 2026, after build #20.

## 1. What this is

Madeira runs Windows games on iPad/iPhone. Its stack:

- Wine (submodule `wine`, willfaust/wine) and FEX (x86 → ARM64 emulation).
- ARM64EC "farm" DLLs (`build/wine-pe/farm-modules.txt`).
- `madeira-d3d12`: D3D12 → Metal, DXIL through Apple's Metal Shader Converter.
- DXMT for D3D11/D3D9 (submodule `dxmt`, which also holds `winemetal`).
- Madeira Dock (Steam).

The iOS-specific ntdll code is in `build/ntdll-unix/` (`virtual_ios.c` is the
memory manager, more than 30k lines). The app is Swift, in `app/Madeira/`.

Every Windows process is a pseudo-process inside ONE iOS process with ONE
address space. Windows memory lives in [0x70,0x80) GB:

- guest heaps from 0x70 GB;
- a CEF/PartitionAlloc band at 0x74–0x7C GB;
- FEX at 0x7C–0x80 GB.

The largest free run is about 32 GB. Most "out of memory" problems come from
that layout, not from RAM.

## 2. Hard rules

- **Never modify, merge into, force-push or rebase** `codex/pr-build-baseline`
  (the working baseline, build #6, Dreamcore works on it) or
  `codex/subliminal-ue58-experiment`. Both heads were checked unchanged after
  every push:
  - `codex/pr-build-baseline` = `3e57110…`
  - `codex/subliminal-ue58-experiment` = `9bd5f9b…`
- Work happens on **`codex/pr-build-steam-rng-fix`** in Vaiskl/Madeira (`origin`).
- Dreamcore (a UE5 game) must keep working. Anything risky goes behind a
  madeira.cfg switch, defaulting to off unless the change is clearly safe.
- Diagnostics are off by default; builds should carry real fixes.
- No anti-cheat circumvention (BattlEye, EAC and the like) and no DRM removal.

## 3. How builds work (no Mac needed)

GitHub paused Actions on the fork, so builds run in a separate public repo,
**Vaiskl/Madeira-build**.

- Each build there is a single snapshot commit of `codex/pr-build-steam-rng-fix`.
  Its parent is the previous snapshot. It is pushed to the branch of the same
  name in Madeira-build.
- Full history stays on `origin`.

```
git remote add build https://github.com/Vaiskl/Madeira-build.git   # once
git push origin HEAD
git fetch build
P=$(git rev-parse build/codex/pr-build-steam-rng-fix)
C=$(git commit-tree HEAD^{tree} -p $P -m "Snapshot of Vaiskl/Madeira codex/pr-build-steam-rng-fix @ $(git rev-parse --short HEAD) (build #N)")
git push build $C:refs/heads/codex/pr-build-steam-rng-fix
```

- The workflow is `.github/workflows/build.yml`, runner label `xcode-27`.
  A run takes 30–60 min, and the IPA is the artifact `Madeira-ipa`.
- Runners stop being available after **18:00 Perth time (10:00 UTC)**.
  Sam prefers fewer, bigger builds.
- Host checks you can run on Linux: `tests/host/check-*.py`.
  - CI runs: check-build-inputs, check-ci-component-keys, check-runtime-components
    and a few others.
  - Swift checks need `swiftc`, which isn't available on Linux. Swift is only
    compiled in CI's `app` job, so write Swift carefully.
  - Adding a new `.swift` file needs `app/Madeira.xcodeproj/project.pbxproj`
    entries; prefer extending an existing file.

## 4. Device and testing

- Device: iPad Air M4 (iPad16,8), iPadOS 27.3, about 11.8 GB RAM. iOS kills the
  app at about 8 GB.
- Steam games are on an external SSD, launched through Madeira Dock.
- Sam tests and sends the "Get Help from Claude" bundle:
  - madeira-summary.txt
  - madeira-last-game-log.txt (often 20+ MB: grep it, don't read it whole)
  - madeira-log.txt
  - madeira.cfg
  - the game's cfg
- Each game has its own config file: Game details > Advanced > This game's config,
  stored in Application Support/GameConfigs. Global settings go in
  Documents/madeira.cfg. `[game-cfg]` in the log shows what applied.
- Useful log tags:
  - `[binned3-512]`, `[binned3-auto]`: UE5 allocator
  - `[jit-pool] EXHAUSTED`, `[dll-missing] status=c0000017`: code memory
  - `[madeira-d3d12]`, `[madeira-ir]`: D3D12/shaders
  - `skips by site (cumulative): L<line>`: draws skipped, by source line
  - `[h264t]`: video decoder
  - `[auto-fix]`
  - `[at-trace]`, `[exc-trace]`: Forza

## 5. What builds #16–#20 did

| Build | Change | Files |
|---|---|---|
| #16–#18 | Subliminal (UE 5.8.4): FMallocBinned3 reserves 48 GB, which never fits. The in-memory "binned3-512" patch makes the pools 512 MB (24 GB reserve). There are 12 sites; the 12th, a loop reload in the free-bundles function, was found from a `[b3-dump]`. Relocation handles game updates. | `virtual_ios.c` (`ios_b3_*`), `docs/compatibility/subliminal-binned3-512.md`, `tests/host/check-binned3-512.py` |
| #17 | Forza: Steam writes into the game's memory across pseudo-processes (`[self-vm]`, NtRead/WriteVirtualMemory). | `virtual_ios.c` |
| #18 | D3D12 dual-source blending for DXIL pixel shaders, plus a pipeline fallback (The Complex's menu). | `madeira_ir_unix.mm`, `madeira_d3d12.c` |
| #19 | `ue-binned3-auto` (default on): finds the Binned3 stride constants in ANY UE5 exe from its free-check string and patches them. On Subliminal's real code it finds exactly the 12 verified sites. Also an H.264 decoder MFT on VideoToolbox (`msmpeg2vdec` now in the farm) for Unreal's ElectraPlayer videos. | `virtual_ios.c`, `build/ntdll-unix/wg_transform_h264_ios.c`, `docs/MEDIA.md`, `tests/host/check-wg-h264.py` |
| #20 | Auto-fix (madeira.cfg `auto-fix`, default on): after a failed session it adds known settings to the game's config in an `# auto-fix` block. Also a geometry-emulation vertex shader returned only as `<name>.dxil_irconverter_object_shader` is accepted (Subliminal's VoxelizeVS volume-fog pass had all of its ~15,000 draws per session skipped). | `LogStore.swift` (AutoFix), `LogSummary.swift`, `madeira_d3d12.c` |

| #21 | `env.MADEIRA_SC_PA_EXES`: the Social Club PartitionAlloc layout (`SC_PA_POOLS = 2`) for other Chromium-embedding programs (RaceRoom's RRRE64.exe). Crash reporters no longer named as "the game" in summaries. The build number is stamped into the app (`[build] v0.2.0 build #N (sha)`) from the snapshot subject. | `virtual_ios.c`, `LogSummary.swift`, `tools/build/package-ipa.sh` |

| #22 (queued) | `d3d12-footprint-block` (default on): BC footprints in whole 4x4 blocks with copies clamped to the real mip (Subliminal: ~2,600 Unreal "not aligned to block size" errors a session). `[gdi-early]` ml2101: a GDI object created before user32 set up win32u no longer faults on a NULL handle table (Endless Liminality / UnrealPractice hung at Starting: comctl32's DllMain ran before user32's through an import cycle). `ue.<cvar> = value` lines in a game's config are written into the Unreal game's `Saved/Config/Windows/Engine.ini` [SystemSettings] each launch (`[ue-cvars]` ml2103). | `madeira_d3d12.c`, `build/win32u-unix/{class,syscall}_ios.c`, `Library.swift` (UnrealCvars) |

## 5b. Performance branch

`codex/perf-m4` (branched from this one) holds the performance project: docs/PERF.md
there has the Subliminal baseline profile, ranked bottlenecks and per-switch
estimates; `tools/perf/profile_log.py` compares two sessions' logs. Its switches
are opt-in Quick fixes. Not in the #22 build.

## 6. Game status (21 Dec 2026)

- **Subliminal, #21 log (21 Dec 19:48):** no draws skipped except pso-async in-flight
  (L8604), no command buffer errors, the VoxelizeVS geometry pass now builds. The black
  waterpark, grainy speckle and washed-out light are in the level
  `EP1_WW_Pt1_MegaLights`: the game uses **MegaLights** (GenerateLightSamplesCS,
  ShadeLightSamplesCS, DenoiserTemporal/SpatialCS, VirtualShadowMapTraceLightSamplesCS).
  First test on #22: `ue.r.MegaLights.Allow = 0` in the game's config. If that fixes it,
  the bug is in how a MegaLights shader converts (wave ops / stochastic sampling / its
  denoiser) and can be chased per pass.

- **Subliminal:** in game, about 30 FPS at 944x656 on the High preset (GPU bound).
  - Config: `ue-binned3-512 = 1`, `pool-split = 1`, `env.MADEIRA_X64_IMAGE_NOCOPY = 1`,
    and `pso-async = 1` against stutter.
  - Open: a red fog tint and flat lighting compared with PC, and the light-puzzle
    arcs were missing on #19 (#20 may fix this).
  - Open: some Xbox controller buttons don't work. The game uses XInput 1.4 and
    RawInput, and the sticks and A button reach it. Which buttons fail is still to
    be reported.
- **The Complex: Expedition:** renders with `pool-split = 1`. Videos were white
  (H.264 now decodes in #19/#20, untested). The menu shader was refused (dual-source,
  #18, untested). The cfg needs `env.MADEIRA_X64_IMAGE_NOCOPY = 1` with a capital X.
- **Forza Horizon 5:** signs in to Steam, then dies before a window. Anti-tamper
  placeholder at exe+0x57331d8, a VEH at exe+0x5715a98. Untested since #17.
- **The Complex:** `env.MADEIRA_WG_64BIT = 1` (needed for its MP4 videos through the MF
  source resolver; `mfmp4srcsnk.dll` is absent so Wine falls back to winegstreamer's
  wg_parser) crashed once at startup (c0000005 in the exe's static init); unconfirmed
  whether the line or a race is the cause.
- **The Complex, videos (16:54 run, #20):** without NOCOPY (NOCOPY crashes it in its static
  init) and with `env.MADEIRA_WG_64BIT = 1`, the MF source resolver falls back to winegstreamer
  and `[wg-parser]` opens the MP4s (H.264 1920x1080 on VideoToolbox, AAC on AudioToolbox). The
  media session's topology loader then needs `resampledmo.dll` (missing from the farm), and
  winegstreamer's resampler needs a PCM/float `wg_transform` (the iOS transform only does WMA
  and H.264), so playback never starts and the UI stays white. **Next:** add resampledmo to the
  farm + a PCM/float convert/resample path in `winegstreamer_unixlib_ios.c`.
- **RaceRoom:** chrome_elf.dll's PartitionAlloc asks 32 GB/64 GB; config needs the
  Chromium set (section 5 of the Give-to-Claude guide) plus `env.MADEIRA_SC_PA_EXES = RRRE64.exe` (#21).
- **Dreamcore:** works on the baseline; keep it working.
- CS2 is out of scope.

## 7. Ideas queued for #21

- A UE5 auto-profile: detect `Engine\Binaries` plus `*-Win64-Shipping.exe` and apply
  `pool-split`, `NOCOPY` and `pso-async` on first launch, never to a game that
  already has its own config.
- The controller fix, once the failing buttons are known.
- The Subliminal fog and lighting, if #20 doesn't fix them.
