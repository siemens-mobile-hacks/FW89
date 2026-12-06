# Task briefs

One brief per roadmap task. The list, order and dependencies are in [../roadmap.md](../roadmap.md).
A task agent reads [../../AGENTS.md](../../AGENTS.md), [../../BRIEF.md](../../BRIEF.md) and its
brief, then the documents the brief names.

## Brief layout

Every brief has the same parts:
- **Header table:** milestone, lane, dependencies, the tasks it unblocks, and the worktree name
  (`/workspace/FW89-wt/<name>`, branch `fw89-<name>`).
- **Goal:** the result in one or two sentences.
- **Context:** what to read and what is already known.
- **Deliverables:** files and behaviour the task must produce.
- **Acceptance:** checks the coordinator runs before merging. Emulator checks run on both phones
  unless the brief says otherwise.
- **Out of scope:** what not to do, even if it looks related.

The coordinator updates a brief when an earlier task changes its inputs, and records the change in
the brief's "Updates" section at the end.
