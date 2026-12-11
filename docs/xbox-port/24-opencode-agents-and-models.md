# 24 — OpenCode: models, subagents and routine for this port

The repository pins each OpenCode subagent in `.opencode/agents/` using `model: provider/model#variant`.
The main session uses the user's selected model. The assignments below were checked against the local OpenAI catalog on 2026-12-11.

| Work | Agents | Model and reasoning effort | Why |
|---|---|---|---|
| Lookup, builds, handoff | `g64-scout`, `g64-builder`, `g64-scribe` | `openai/gpt-6-luna#low` | Follow bounded commands or record supplied facts. |
| Logs and research | `g64-log-reader`, `g64-researcher`, `port-researcher` | `openai/gpt-6.2-sol#medium` | Compare evidence across runs and reference implementations. |
| Fidelity and sync | `g64-fidelity`, `fidelity-reviewer`, `upstream-sync` | `openai/gpt-6.2-astra#high` | Assess cross-file regressions, incremental upstream drift and merge conflicts. |

## Project subagents (`.opencode/agents/`)

| Subagent | Does | May not |
|---|---|---|
| `g64-scout` | One precise lookup with `file:line` across gopher64, paraLLEl-RDP/Granite, `../mesa-uwp` and the reference ports | Edit. Shell beyond `git log/show/grep/status` and `rg` asks |
| `g64-log-reader` | Reads `gopher64-host.log` (PC or Xbox) and extracts the fixed doc 23 evidence set: hashes, `G64-DZN-CAPS/FMT/WARN`, `vi-probe`, heartbeat, watchdog, crash and Dozen errors. Diffs two runs | Edit; conclude what the bug is |
| `g64-fidelity` | Pre-commit check against [00](00-upstream-fidelity-rules.md): gated `UWP-PORT` hooks, no churn, submodules, absolute paths, inventory, commit identity | Edit. It is advisory |
| `g64-builder` | Runs the named cargo, UWP staticlib, Dozen MSBuild, `build-host.ps1` or `scripts/uwp/tests` command. Returns PASS/FAIL, the first error and SHA-256 hashes | Edit, commit, push, install, deploy or launch (denied by permission rules) |
| `g64-scribe` | Appends the dated handoff entry, updates Current state, archives old entries, ticks [10](10-roadmap-checklist.md), **only from facts the main agent hands over** | Edit any other file; run shell; invent results |
| `g64-researcher` | Prior art in the sibling ports and the public Dozen-on-Xbox projects, marked verified or inferred | Edit; clone into `../` |

The global agents in `~/.config/opencode/agents/` (`scout`, `worker`, `runner`, `analyst`) still
exist. Prefer the `g64-*` ones here, because they carry this port's rules and paths.

Rules for every agent:
- **The main agent verifies** every subagent claim in the cited file before acting on it. Cheap
  models make confident mistakes.
- **Subagents never write port code, hooks or Dozen patches.** The main agent does that.
- **Xbox:** no agent ever deploys, installs or launches on the Xbox; only the user performs F5.
  Once the user confirms the app is running, the main agent may query the live HTTP probe
  through `$env:GOPHER64_XBOX_PROBE_URL` for diagnostics, as allowed by `AGENTS.md`.
- **W11-4NSYSB4:** nothing that opens a window or a game, ever. That machine is corporate.
- **Pushing:** only after the user says so.

To change a subagent's model, edit the `model:` line of its `.md` file.

## Routine for one step of doc 23 (or any port task)

1. **Main agent:**
   - Read `CLAUDE.md`, `AGENTS.md`, the Current state section of
     [memory-handoff](memory-handoff.md), and the doc for the task (e.g.
     [23](23-xbox-visual-distortion-plan.md) §7).
   - Use `g64-scout` for uncertain code sites and `g64-researcher` when prior art matters.
   - Check the claims, then tell the user the plan in at most 10 lines.
2. **Main agent:** make the change: hooks, port code, or the Dozen patch in `../mesa-uwp`.
3. **`g64-builder`:** the builds and tests the change needs. The main agent fixes real failures.
4. **`g64-fidelity`:** before each gopher64 commit. The main agent fixes real violations and
   commits.
5. **User:** F5 on PC and/or the Xbox run, with the `env.txt` lines from doc 23. Then hand over
   `gopher64-host.log` and the BMPs.
6. **`g64-log-reader`:** extracts the evidence. The main agent reads the key lines itself, and the
   images (doc 23 §6 shows how to convert BMPs to PNG).
7. **`g64-scribe` when available:** writes the handoff entry from the facts the main agent passes. The main agent
   commits it.

## Session prompt to paste into OpenCode

> You are continuing the gopher64 Xbox Series (UWP Dev Mode) port. Read `AGENTS.md`, `CLAUDE.md`, the Current state in `docs/xbox-port/memory-handoff.md`, and the relevant plan. Identify the machine with `$env:COMPUTERNAME`. Use project subagents for bounded work when available; verify their claims. Main agent writes code and decides. Review each new upstream hook under R10/D-19 before committing. Never deploy to or launch on my Xbox, never open a game or window on W11-4NSYSB4, never change submodules, and never push without my OK. Once I confirm the Xbox app is running, the main agent may query its HTTP probe. Speak Portuguese; write repository docs and commits in English. Tell me the next step, checks, and any user-run test before changing code.
