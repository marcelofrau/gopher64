# Agent instructions

- Read `CLAUDE.md` and `docs/xbox-port/memory-handoff.md` before working on the Xbox port.
- Identify the current machine at the start of work (`$env:COMPUTERNAME` in PowerShell; otherwise `hostname`). Use the reported name in machine-specific memories and handoff entries; if unavailable, record it as unknown. Do not infer machine capabilities from the agent or model name.
- Update `docs/xbox-port/memory-handoff.md` only when the user explicitly requests a handoff, or at a completed milestone when durable cross-machine context would otherwise be lost. Do not append an entry for routine replies, intermediate edits, questions, or retries. Keep each requested entry concise and mark untested items explicitly; never include secrets, console addresses, or machine-specific absolute paths.
- Commit only at a completed milestone or when the user explicitly requests a commit. Include a handoff update only when the handoff trigger above applies. Do not stage unrelated user work or push unless the user asks.
- Never deploy to, install on, or launch on the user's Xbox. Only the user performs console deployment or VS F5. Once the user confirms the app is running, the agent may query the app's live HTTP probe endpoint (using `$env:GOPHER64_XBOX_PROBE_URL`, never committing console IPs) for diagnostics.
- On `W11-4NSYSB4` (a corporate machine) never launch the emulator, a ROM or anything that opens a window; builds and headless checks only.

## OpenCode

- GitHub Copilot MAI model assignments and the per-step routine are in `docs/xbox-port/24-opencode-agents-and-models.md`.
- Delegate only when the subtask saves substantial time or needs isolated evidence. Use concise prompts with exact scope and return format.
- Project subagents:
  - `g64-scout`: lookups;
  - `g64-researcher`: prior art;
  - `g64-builder`: builds and tests;
  - `g64-fidelity`: one review before a milestone commit;
  - `g64-log-reader`: run logs;
  - `g64-scribe`: only when handoff is explicitly requested or the milestone trigger applies.
- Writing code and taking decisions stay with the main agent. Verify only claims that affect the current decision; cite source paths already returned.
- If delegation is unavailable or conflicts with the active harness, do the check directly; never treat an agent verdict as a substitute for evidence.
