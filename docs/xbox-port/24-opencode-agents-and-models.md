# 24 — OpenCode: models, subagents and routine for this port

The repository pins each OpenCode subagent in `.opencode/agents/` using `model: provider/model#variant`.
The main session uses the user's selected model. [D-20](03-decisions.md#d-20) records the routing decision. The assignments below were checked against the available model catalog on 2026-12-11.

| Work | Agents | Model and reasoning effort | Why |
|---|---|---|---|
| Lookup, builds, handoff, commits | `g64-scout`, `g64-builder`, `g64-scribe`, `g64-committer` | `github-copilot/mai-code-2-flash#low` | Follow bounded commands or record supplied facts. |
| Log extraction | `g64-log-reader` | `github-copilot/mai-code-2-flash#medium` | Extract fixed evidence fields; main agent checks key lines. |
| Prior art | `g64-researcher`, `port-researcher` | `github-copilot/mai-code-2#medium` | Find cited reference implementations; main agent checks sources. |
| Fidelity and sync | `g64-fidelity`, `fidelity-reviewer`, `upstream-sync` | `github-copilot/mai-code-2#medium` | Assess cross-file regressions, incremental upstream drift and merge conflicts. |

## Project subagents (`.opencode/agents/`)

| Subagent | Does | May not |
|---|---|---|
| `g64-scout` | One precise lookup with `file:line` across gopher64, paraLLEl-RDP/Granite, `../mesa-uwp` and the reference ports | Edit. Shell beyond `git log/show/grep/status` and `rg` asks |
| `g64-log-reader` | Reads `gopher64-host.log` (PC or Xbox) and extracts the fixed doc 23 evidence set: hashes, `G64-DZN-CAPS/FMT/WARN`, `vi-probe`, heartbeat, watchdog, crash and Dozen errors. Diffs two runs | Edit; conclude what the bug is |
| `g64-fidelity` | Pre-commit check against [00](00-upstream-fidelity-rules.md): gated `UWP-PORT` hooks, no churn, submodules, absolute paths, inventory, commit identity | Edit. It is advisory |
| `g64-builder` | Runs the named cargo, UWP staticlib, Dozen MSBuild, `build-host.ps1` or `scripts/uwp/tests` command. Returns PASS/FAIL, the first error and SHA-256 hashes | Edit, commit, push, install, deploy or launch (denied by permission rules) |
| `g64-scribe` | Appends the dated handoff entry, updates Current state, archives old entries, ticks [10](10-roadmap-checklist.md), **only from facts the main agent hands over** | Edit any other file; run shell; invent results |
| `g64-committer` | Verifies the main agent's pre-staged approved paths and identity after fidelity review, then commits once | Stage or edit files, bypass checks, push, reset or amend |
| `g64-researcher` | Prior art in the sibling ports and the public Dozen-on-Xbox projects, marked verified or inferred | Edit; clone into `../` |

The global agents in `~/.config/opencode/agents/` (`scout`, `worker`, `runner`, `analyst`) still
exist. Prefer the `g64-*` ones here, because they carry this port's rules and paths.

Rules for every agent:
- **Delegate only for a bounded subtask that saves time or isolates evidence.** Keep prompts and
  outputs concise; do not launch agents for routine one-file edits or simple lookups.
- **The main agent verifies only decision-critical claims** in the cited file before acting. Do
  not repeat evidence or full context already available in the prompt.
- **Subagents never write port code, hooks or Dozen patches.** The main agent does that.
- **The main agent approves the exact files, message and checks before delegating a commit.**
  It stages exact paths and writes the approved message to `.git/G64_COMMIT_MSG` in the
  canonical repository. The committer can run only the fixed `git commit -F` command and
  exact read-only checks. The main agent verifies the returned commit, removes its message
  file, and checks tree status. No blind stage-all or automated push.
- **Xbox:** no agent ever deploys, installs or launches on the Xbox; only the user performs F5.
  Once the user confirms the app is running, the main agent may query the live HTTP probe
  through `$env:GOPHER64_XBOX_PROBE_URL` for diagnostics, as allowed by `AGENTS.md`.
- **W11-4NSYSB4:** nothing that opens a window or a game, ever. That machine is corporate.
- **Pushing:** only after the user says so.

To change a subagent's model, edit the `model:` line of its `.md` file.

## Live Xbox probe: verify build identity before comparing results

The existing `g64-live-probe` skill and `scripts/uwp/probe.ps1` provide read-only `diag`,
`status`, `config`, `perf`, and `logs`. Only the main agent connects after the user confirms
the app is running; `g64-log-reader` may extract evidence from saved output. Never pass the
console address in a subagent prompt or commit it to the repository.

Every Xbox probe report identifies the observed package version, device/build mode, game
title, effective graphics settings and overrides, relevant environment flags, and the
installed `vulkan_dzn.dll` and `dxil.dll` SHA-256 values from startup logs. For VS F5,
compare the observed package version with the `UWP development package version:` line
in VS Output: `prepare-host.ps1` combines the `Cargo.toml` version with a local build counter (`out/uwp-host/build-number.txt`) unless
`Gopher64PackageVersion` is supplied. For an
explicit MSIX deployment, compare against that MSIX version and record its local hash.
Compare the installed DLL hashes with the intended Mesa build.
Never equate a local MSIX hash with an unavailable installed package hash.
A package version alone cannot prove
the host binary matches a local commit. Label absent hashes or unmatched packages
**unverified**, not correct. Then report log failures, frame age, VI/s and frame timing,
separating current metrics from earlier slow or audio-underrun intervals. Do not treat
an absent `jit-smoke` log as a passing executable-memory test.

## Routine for one step of doc 23 (or any port task)

1. **Main agent:**
   - Read `CLAUDE.md`, `AGENTS.md`, the Current state section of
     [memory-handoff](memory-handoff.md), and the doc for the task (e.g.
     [23](23-xbox-visual-distortion-plan.md) §7).
   - Use `g64-scout` for uncertain code sites and `g64-researcher` when prior art matters.
   - Check the claims, then tell the user the plan in at most 10 lines.
2. **Main agent:** make the change: hooks, port code, or the Dozen patch in `../mesa-uwp`.
3. **`g64-builder`:** the builds and tests the change needs. The main agent fixes real failures.
4. **`g64-fidelity`:** once before a completed milestone commit. Skip routine per-edit reviews.
   The main agent fixes real violations, stages approved paths, then `g64-committer` commits.
5. **User:** F5 on PC and/or the Xbox run, with the `env.txt` lines from doc 23. Then hand over
   `gopher64-host.log` and the BMPs.
6. **`g64-log-reader`:** extracts the evidence. The main agent reads the key lines itself, and the
   images (doc 23 §6 shows how to convert BMPs to PNG).
7. **`g64-scribe` only on request or at a completed milestone:** writes a concise handoff from
   supplied facts. Skip it for routine replies, retries and intermediate edits.

## Session prompt to paste into OpenCode

> You are continuing the gopher64 Xbox Series (UWP Dev Mode) port. Read `AGENTS.md`, `CLAUDE.md`, the Current state in `docs/xbox-port/memory-handoff.md`, and the relevant plan. Identify the machine with `$env:COMPUTERNAME`. Use project subagents for bounded work when available; verify their claims. Main agent writes code and decides. Review each new upstream hook under R10/D-19 before committing. Never deploy to or launch on my Xbox, never open a game or window on W11-4NSYSB4, never change submodules, and never push without my OK. Once I confirm the Xbox app is running, the main agent may query its HTTP probe. Speak Portuguese; write repository docs and commits in English. Tell me the next step, checks, and any user-run test before changing code.
