# Agent instructions

- Read `CLAUDE.md` and `docs/xbox-port/memory-handoff.md` before working on the Xbox port.
- Identify the current machine at the start of work (`$env:COMPUTERNAME` in PowerShell; otherwise `hostname`). Use the reported name in machine-specific memories and handoff entries; if unavailable, record it as unknown. Do not infer machine capabilities from the agent or model name.
- After every interaction, append an English dated entry to `docs/xbox-port/memory-handoff.md` with the machine name, work or decisions, evidence, failed attempts, tests, and remaining work. Mark untested items explicitly; never include secrets, console addresses, or machine-specific absolute paths.
- Commit the agent's own changes in logical increments, including the handoff update. Do not stage unrelated user work or push unless the user asks.
- Never deploy to, install on, or launch on the user's Xbox. Only the user performs console deployment or VS F5. Once the user confirms the app is running, the agent may query the app's live HTTP probe endpoint (using `$env:GOPHER64_XBOX_PROBE_URL`, never committing console IPs) for diagnostics.
- On `W11-4NSYSB4` (a corporate machine) never launch the emulator, a ROM or anything that opens a window; builds and headless checks only.

## OpenCode

- OpenAI model assignments and the per-step routine are in `docs/xbox-port/24-opencode-agents-and-models.md`.
- When delegation is available, use the project subagents in `.opencode/agents/` for bounded tasks:
  - `g64-scout`: lookups;
  - `g64-researcher`: prior art;
  - `g64-builder`: builds and tests;
  - `g64-fidelity`: the check before every commit;
  - `g64-log-reader`: run logs;
  - `g64-scribe`: the handoff entry.
- Writing code and taking decisions stay with the main agent. Check what a subagent claims in the cited file before using it.
- If delegation is unavailable or conflicts with the active harness, do the check directly; never treat an agent verdict as a substitute for evidence.
