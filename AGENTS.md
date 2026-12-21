# Instructions for AI assistants

Read [docs/HANDOFF.md](docs/HANDOFF.md) first: project overview, the branches you must never touch,
how builds run (Vaiskl/Madeira-build), how to read device logs, and the current state of the work.

Short version:
- Work on `codex/pr-build-steam-rng-fix`. Never modify `codex/pr-build-baseline` or `codex/subliminal-ue58-experiment`.
- Keep Dreamcore working; risky changes go behind a madeira.cfg switch.
- Builds: push a single-commit snapshot to Vaiskl/Madeira-build (docs/HANDOFF.md section 3); runners stop at 18:00 Perth.
- Logs are huge: grep them for the tags in docs/HANDOFF.md section 4.
- Update docs/HANDOFF.md (status and build table) whenever you ship a build.
