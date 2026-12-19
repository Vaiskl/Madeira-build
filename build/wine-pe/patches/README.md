# Wine PE source patches

Changes this repository makes to the `wine` submodule's PE (Windows-side)
sources without moving the pin. `build/wine-pe/source-patches.sh` applies them
before the ARM64EC and aarch64 farms are built (`build/windows-runtime/build.sh`,
or `build-modules.sh` run on its own) and restores the submodule's files when
the build ends. A patch that no longer applies to the pinned Wine stops the
build; refresh it against the new pin.

The unix-side half of a change lives in `build/ntdll-unix/patches/`, applied by
`build/ntdll-unix/build.sh` to its `obj/` copy of the file.

## 0001-cryptbase-steam-rng.patch (with ntdll-unix 0001)

Steam's `tier0_s64.dll` asserts `src\tier0\platform.cpp (1026) : bRtlGenRandomOK`
and exits ("Fatal assert; application exiting", then the
steamerrorreporter64.exe spawn) when `RtlGenRandom`
(`advapi32!SystemFunction036` → `cryptbase`) fails. It did, in every
Steam-initialising process: Forza Horizon 5's `dockhost.exe` and Dreamcore's
game executable, on Nightly 0.2.180 and 0.2.212 alike. The same failure shows
as `fixme:bcrypt:BCryptGenRandom called with unsupported parameters, returning
error` and as all-zero GUIDs from `UuidCreate` (Unreal's
`Session CrashGUID > UECC-Windows-000000004000000000000080000000`).

cryptbase gets its bytes from `NtQuerySystemInformation(SystemInterruptInformation)`
with a buffer sized from its own `PEB->NumberOfProcessors`; ntdll's unix side
refused any buffer smaller than the processor count of the *session* `peb`
global with `STATUS_INFO_LENGTH_MISMATCH`. Madeira runs several Windows
processes in one host process (cloned child PEBs, a global that drifts to the
newest child), and a per-game "CPU cores reported" value (`MADEIRA_CPU_COUNT`)
makes the counts differ, so the buffer could be too small and every random
call failed.

- cryptbase: never asks with a zero length, retries once with the length ntdll
  reports, logs an `err` line naming status and counts if it still fails, and
  consumes only the bytes ntdll says it filled.
- ntdll unix: sizes from the calling thread's PEB, fills a shorter whole-entry
  buffer instead of failing it, uses `arc4random_buf` on Apple (it cannot fail;
  `/dev/urandom` failures were silent), and prints one `[steam-rng]` line the
  first time the sizes disagree.

## 0002-exc-trace-veh-and-exe-tls.patch (ntdll)

Forza Horizon 5 dies at `ForzaHorizon5.exe+0x57331d8` with `c000001d`: the function there starts with
`3f`, an invalid x64 opcode, in the file on disk, and is called directly during CRT static
initialisation. Either a vectored handler is meant to catch it, or a TLS callback is meant to rewrite
it before the entry point.

- `MADEIRA_EXC_TRACE=1`: `[exc-trace]` lines for vectored-handler registration (handler, first,
  caller), and for every exception other than an access violation: the dispatch (and whether any
  vectored handler is registered), each vectored handler called and what it returned. 64 of each.
  Off: one environment read.
- Always: `[tls-exe]` lines for the main executable's process-attach TLS callbacks (the existing
  `[tls-life]` lines stop after 24 modules, before the game's own executable), and an `ERR` when a TLS
  callback raises, which Wine otherwise swallows silently while skipping the module's remaining
  callbacks.

The unix half of the same switch is in `build/ntdll-unix` (`[at-trace]` in `process_ios.c`,
`thread_ios.c`, `virtual_ios.c`). Evidence so far (build #12 log, 17:59): the exe's two TLS
callbacks run with no exception; just before the crash it reserves 16 MB of RWX memory right after
its own image (`req_addr=0x13e30c000`), FEX marks it as self-modifying code, and the next thing that
runs is the 5 invalid bytes at `0x57331d8`, which are followed by an ordinary prologue: a 5-byte
slot where a `jmp rel32` into that region is evidently meant to be written. No protection change on
`.text` was requested after the loader's own, so whatever should write that jump never tried.

### Build #15 result: the write that fails

With `MADEIRA_EXC_TRACE=1`: no vectored handler is ever registered; the exe's two TLS callbacks run
and return. Then, on the game's main thread, a fresh RW page is allocated (`0x7045f10000`) and
`NtWriteVirtualMemory(process=0x3d0, that page, 0x5c bytes)` returns **c0000022** — a real handle to
the game's own process, sent to the server, which cannot reach into an iOS process. The 16 MB RWX
region is reserved next, and the game runs into the 5 placeholder bytes. Fix:
`build/ntdll-unix/virtual_ios.c` `[self-vm]` (madeira.cfg `self-vm-write`, default 1) serves reads
and writes through a real handle to the calling process in-process, as Windows and Wine on Linux do.
