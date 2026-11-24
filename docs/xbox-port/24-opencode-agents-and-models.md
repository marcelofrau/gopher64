# 24 — OpenCode: models, subagents and routine for this port

This file is the reference for the user to review and for OpenCode agents to follow. It was
written on 2026-11-24 on W11-4NSYSB4.
- The prices and caps come from the sibling project's guide (`../NYKRA_Before`,
  `rea/NYKRA_Reconstructed/MODELOS_E_AGENTES.md`), checked by the user in the OpenCode Console the
  same day.
- Prices change. Re-check them with §7.

## 1. How the OpenCode Go quota works

- **One balance:** every paid model draws from the same monthly balance.
- **Three limits:**
  - 5 hours: up to 20% of the monthly balance, counted from the first use;
  - week: up to 50%, reset on Monday 00:00 UTC;
  - month: reset when the plan renews.
- **Per-model cap:** each model has its own monthly dollar cap (`go.monthly_usage`), and spending
  counts as a percentage of that cap.
  - So what drains the quota is **price ÷ cap**, not the token price alone.
- **Peak hours:** the DeepSeek models and Gemini 4 Argon cost **2×** on weekdays, 01–04 and
  06–10 UTC. Avoid them then, or switch the subagent to `glm-5.3-flash` for that stretch.
- **When a limit is hit:** switch to a free model, or enable "Extra Usage", which bills the
  Console's prepaid balance.

## 2. Which model for which role

| Role | Model (`opencode-go/...`) | Input / output per 1M | Go cap/month | Use for |
|---|---|---|---|---|
| **Main agent** | `glm-5.3` | $0.56 / $1.76 with the 60% discount (list $1.40 / $4.40) | $200 | Talking to the user, deciding, writing C/C++/Rust hooks and port code, reading Dozen or paraLLEl-RDP code, following doc 23 |
| Lookups, logs, fidelity, research | `deepseek-v4.1-flash` | $0.15 / $0.60 | $100 | `g64-scout`, `g64-log-reader`, `g64-fidelity`, `g64-researcher` |
| Builds and bookkeeping | `glm-5.3-flash` | $0.15 / $0.50 | $60 | `g64-builder`, `g64-scribe` |
| Rescue (rare) | `deepseek-v4-pro` | $0.66 / $1.98 | only $15 | One hard question after two failed tries by the main agent, for example a DXIL or `nir_to_dxil` pass. Roughly 6× the quota weight of `glm-5.3` |
| Avoid | `kimi-k3`, `kimi-k3.1-pro`, `qwen4-max`, `qwen3.8-max`, `grok-4.7`, `gemini-4-argon` | $2–3 / $6–15 | $15–30 | They drain the quota fast with no clear gain here |
| Never | any model with `training: true` (e.g. `iceman-contributor-free`, `muse-spark-*`) | — | — | The provider trains on what you send |

**Hand to a Claude session instead** when:
- a root cause spans Dozen, DXIL and paraLLEl-RDP together, as F1 in doc 23 did;
- a design touches the fidelity budget;
- the main agent has gone around the same hypothesis twice.

Paste the relevant handoff entry and logs into that session.

## 3. Project subagents (`.opencode/agents/`)

| Subagent | Model | Does | May not |
|---|---|---|---|
| `g64-scout` | `deepseek-v4.1-flash` | One precise lookup with `file:line` across gopher64, paraLLEl-RDP/Granite, `../mesa-uwp` and the reference ports | Edit. Shell beyond `git log/show/grep/status` and `rg` asks |
| `g64-log-reader` | `deepseek-v4.1-flash` | Reads `gopher64-host.log` (PC or Xbox) and extracts the fixed doc 23 evidence set: hashes, `G64-DZN-CAPS/FMT/WARN`, `vi-probe`, heartbeat, watchdog, crash and Dozen errors. Diffs two runs | Edit; conclude what the bug is |
| `g64-fidelity` | `deepseek-v4.1-flash` | Pre-commit check against [00](00-upstream-fidelity-rules.md): gated `UWP-PORT` hooks, no churn, submodules, absolute paths, inventory, commit identity | Edit. It is advisory |
| `g64-builder` | `glm-5.3-flash` | Runs the named cargo, UWP staticlib, Dozen MSBuild, `build-host.ps1` or `scripts/uwp/tests` command. Returns PASS/FAIL, the first error and SHA-256 hashes | Edit, commit, push, install, deploy or launch (denied by permission rules) |
| `g64-scribe` | `glm-5.3-flash` | Appends the dated handoff entry, updates Current state, archives old entries, ticks [10](10-roadmap-checklist.md), **only from facts the main agent hands over** | Edit any other file; run shell; invent results |
| `g64-researcher` | `deepseek-v4.1-flash` | Prior art in the sibling ports and the public Dozen-on-Xbox projects, marked verified or inferred | Edit; clone into `../` |

The global agents in `~/.config/opencode/agents/` (`scout`, `worker`, `runner`, `analyst`) still
exist. Prefer the `g64-*` ones here, because they carry this port's rules and paths.

Rules for every agent:
- **The main agent verifies** every subagent claim in the cited file before acting on it. Cheap
  models make confident mistakes.
- **Subagents never write port code, hooks or Dozen patches.** The main agent does that.
- **Xbox:** no agent ever connects to, deploys to or launches on the Xbox. The user does it, and
  the user presses F5.
- **W11-4NSYSB4:** nothing that opens a window or a game, ever. That machine is corporate.
- **Pushing:** only after the user says so.

To change a subagent's model, edit the `model:` line of its `.md` file.

## 4. Routine for one step of doc 23 (or any port task)

1. **Main agent:**
   - Read `CLAUDE.md`, `AGENTS.md`, the Current state section of
     [memory-handoff](memory-handoff.md), and the doc for the task (e.g.
     [23](23-xbox-visual-distortion-plan.md) §7).
   - Ask `g64-scout` for the exact code sites and `g64-researcher` for prior art.
   - Check the claims, then tell the user the plan in at most 10 lines.
2. **Main agent:** make the change: hooks, port code, or the Dozen patch in `../mesa-uwp`.
3. **`g64-builder`:** the builds and tests the change needs. The main agent fixes real failures.
4. **`g64-fidelity`:** before each gopher64 commit. The main agent fixes real violations and
   commits.
5. **User:** F5 on PC and/or the Xbox run, with the `env.txt` lines from doc 23. Then hand over
   `gopher64-host.log` and the BMPs.
6. **`g64-log-reader`:** extracts the evidence. The main agent reads the key lines itself, and the
   images (doc 23 §6 shows how to convert BMPs to PNG).
7. **`g64-scribe`:** writes the handoff entry from the facts the main agent passes. The main agent
   commits it.

## 5. Session prompt to paste into OpenCode

> You are continuing the gopher64 Xbox Series (UWP Dev Mode) port. Read `CLAUDE.md`, `AGENTS.md`, `docs/xbox-port/24-opencode-agents-and-models.md`, then the "Current state" section of `docs/xbox-port/memory-handoff.md` and the plan it points to (currently `docs/xbox-port/23-xbox-visual-distortion-plan.md`). Run `$env:COMPUTERNAME` first and use that name in the handoff. Work only on the next open step of the plan. **Delegate:** `g64-scout` for lookups, `g64-researcher` for prior art, `g64-builder` for builds and tests, `g64-fidelity` before every commit, `g64-log-reader` for my logs, `g64-scribe` for the handoff entry. Writing code and deciding stay with you; check in the cited file what a subagent claims. Never deploy to or launch on my Xbox, never open a game or window on W11-4NSYSB4, never touch submodules, and never push without my OK. Talk to me in Portuguese; write docs, commits and the handoff in English. Start by telling me, in at most 10 lines, the step you will do, what you will run, and what I must do (F5, Xbox run, `env.txt` lines).

## 6. Saving quota

- **One session per step.** A long context is what costs the most.
- **Logs never go into the main context whole.** `g64-log-reader` extracts them.
- **Build output never goes into the main context whole.** `g64-builder` filters it.
- **Avoid peak hours** with the DeepSeek models.
- **Track spending** in the Console, or with `GET https://opencode.ai/inference/go/v1/usage`
  (with your key).

## 7. Re-checking prices and caps

```powershell
$j = curl.exe -s https://opencode.ai/inference/go/v1/models | ConvertFrom-Json
$j.data | % { [pscustomobject]@{ id=$_.id; input=$_.cost.text.input.price; output=$_.cost.text.output.price; go_cap=$_.go.monthly_usage.go; peak=($_.cost.multipliers | % factor) -join ','; trains=$_.go.training } } | Sort-Object output | Format-Table -AutoSize
```

Temporary discounts, like the GLM 5.3 one, show only in the Console and on the Zen page.

Sources:
- `https://opencode.ai/docs/go/`
- `https://opencode.ai/inference/go/v1/models`
- `https://opencode.ai/docs/agents/`: the V2 frontmatter, with `permissions` as an ordered rule
  list, the `shell` action, and the last matching rule wins
- `https://opencode.ai/docs/permissions/`
