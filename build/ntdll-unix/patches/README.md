# ntdll unix-side patches

Unified diffs against the pinned `wine/dlls/ntdll/unix/system.c`. `build.sh`
copies the file to `obj/system_ios.c`, applies every patch here in order (no
fuzz; the build fails if one does not apply) and compiles the copy as
`system.o`. The submodule itself is never modified.

- `0001-steam-rng-system-interrupt-information.patch`: the unix half of the
  Steam `bRtlGenRandomOK` fix; see `build/wine-pe/patches/README.md`.
