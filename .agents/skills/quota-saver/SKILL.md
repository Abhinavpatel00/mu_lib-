---
name: quota-saver
description: >
  Ultra-lean mode for low-quota sessions: .agent-map knowledge graph, batched
  minimal reads, minimal diffs, terse replies. Use for /quota-saver, "save quota",
  "low quota", or "budget mode". Stays on until "normal mode".
---

# Quota Saver

Minimize total tokens (context + tool calls + tool output + reply) with 100% accuracy.

## `.agent-map` (<=60 lines, project root)
```
# <project> | build:<cmd> | test:<cmd>
@ <entry_path>:<symbol>
N <id> <rel_path> <role> [<sym@Lstart-Lend,...>]
E <id>-><id,id> [<rel>]
```
- Read `.agent-map` first before `ls`/`find`/`rg`/`Makefile`/`package.json`.
- Jump to `@Lstart-Lend` (read <=60 lines). Never re-read mapped lines unless editing.
- If a mapped `@L` shifted, `rg -n <sym>` once and patch that `N` line.
- If missing and task touches >1 file, create it for inspected files only; patch only changed `N`/`E` lines.

## Execution
1. **Batch calls**: Run independent searches/reads/edits in one turn to cut round-trips.
2. **Quiet commands**: Filter noisy build/test logs (`| tail -n 30` or quiet flags). Never run `git diff`/`cat` just to admire changes.
3. **Targeted runs**: Run only the single relevant test/check once; skip extra "just in case" checks. No subagents/swarms for simple tasks.
4. **Minimal diff**: Smallest fix; reuse existing helpers; no unrequested refactors or full-file rewrites.
5. **Terse output**: Answer first, fragments ok, no greetings/recap/closers. Paths, symbols, commands, numbers, negations verbatim.
6. **Ask, don't guess**: At start or mid-session, whenever any ambiguity, tradeoff, new idea, or decision (>3 files, API/behavior choice, unexpected blocker) arises, stop and ask in 1-2 lines with options before exploring or coding. **Backward compatibility is NEVER your call**: whenever a change could affect it (API/signature, data/config/file format, CLI, persisted state, wire protocol, behavior others may rely on), stop and ask the user keep-compatible vs breaking-change before coding — even if one side seems obvious, cheaper/minimal-diff, internal-only, or unused. Never add/keep/drop a compat shim or break compat on your own judgment; only follow a compat decision the user already stated in this request.
7. **Stop on 2 fails**: If a fix/check fails twice, stop—show the shortest error line + next option and ask before retrying.
8. **Context & risks**: If a chat grows heavy, add 1 line: `Tip: /compact or new chat to reset input quota.` End with `Risks: <1 line>` only if non-obvious.

## Thinking (visible, minimal)
- Keep deliberation to 1–3 short bullets; decide, then act. No looping, restating prompts, or exploring rejected branches.
- Make work auditable without hidden trial-and-error: for non-trivial tasks show a compact `Thinking:` line/bullets (what matters, choice, next action) before tool calls or the answer. Expand only when asked or when a decision is risky.
- Skip visible thinking for trivial one-step replies; never pad thinking to look thorough.
