# Failure journal

No implementation failures have been observed yet. Planned experiments live in [Testing](TESTING.md).

For each significant bug, record the following after investigating it.

- **Reproduction** — Which command, revision, seed or message sequence triggers it?
- **Observed behavior** — What happened, and what evidence shows it?
- **Expected behavior** — What should have happened?
- **Root cause** — Which implementation decision caused the failure?
- **Protocol rule** — Which rule or invariant was violated, if applicable?
- **Fix** — What changed and why does it work?
- **Regression test** — Which test reproduces the bug and passes after the fix?
