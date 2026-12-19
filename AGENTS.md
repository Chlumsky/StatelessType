# StatelessType contributor handoff

Start with [the checkpoint and next tasks](docs/PROGRESS.md), then read
[engine internals](docs/INTERNALS.md) and [the public API](include/statelesstype.h).
Read [validation results](docs/VALIDATION.md) for measured coverage and gaps.
Check actual files and Git status before
editing. The original FreeType commit alone does not contain StatelessType.
Preserve existing uncommitted changes. A working tree can contain new source
files that a plain `git diff` does not show.

## Design decisions

- Keep the engine C99, with the `stt_` prefix, immutable faces, fonts and
  prepared glyphs. No current face, global configuration, thread-local
  context, hidden mutable caches or synchronization in the hot path.
- Accept borrowed file bytes. Keep caller-storage setup alongside convenience
  creation. Use `bytes` for storage lengths, 26.6 for pixels and 16.16 for
  axis values. Use destination-first copy functions and descriptive names.
- Preserve allocation-free preparation and rendering, exact FreeType output,
  signed phase offsets, arbitrary positive byte strides and reusable glyphs.
  Keep batching, job scheduling, atlas packing and text layout in applications.
- Scope changes to the task. Preserve upstream licensing and reference
  sources, including legacy drivers. Ask before dropping more functionality.
  The original removal proposal and its exceptions are summarized in PROGRESS.
- Build the CMake target `statelesstype`. The `freetype` target is separate.
  Never introduce a runtime dependency on it to implement an STT operation.

## Verification

Run the focused regression, then the static and shared CTest suites.
For the million-iteration stress runs set `STT_STRESS_ROUNDS=2500`.
See [test instructions](tests/README.md) for shared install and macOS checks.
For engine changes rebuild the two comparison probes and run the relevant
differential checks in PROGRESS. Report skips and mismatches with the font,
mode and reproduction command. Keep local fonts, reports and binaries under
ignored paths. Update the handoff when behavior, coverage or priorities change.
