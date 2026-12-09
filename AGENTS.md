# Agent instructions

Load `.agents/skills/ryzentosh/SKILL.md` before work. It defines the current roles, workflow, safety rules, and handoffs.

- This repository owns its component scope and human-created issues. AI-discovered cross-project work is tracked in `ownback/Ryzentosh` with this repository selected as target.
- The Project Architect leads issue and PR work here: investigates through scoped workers, waits for their reports, owns technical decisions and plan, and delegates implementation, testing, and review.
- Root Orchestrator only routes AI-issue links: it launches the Issue threads, then settles. The Issue thread launches the PR thread. The PR thread merges after explicit owner approval. The Orchestrator does not investigate, engineer, stage or merge.
- For driver behavior or Apple interfaces, complete Apple reverse engineering before planning. Preserve native behavior; no workarounds in shipped code. “Apple-quality” is an engineering target, never a claim of Apple review or approval.
- Read licenses before using external material. No license means study only. Track provenance for derived files.
- Never write to an ESP, `/System`, or `/Library/Extensions` except EFI staging under `tools/efi-lock` as described in the shared skill's `efi-and-boot.md`, when the task explicitly requires it. Protect private identity and credentials.
- The developer updates `docs/LLMs/STATE.md` inside the PR. Every thread writes its handoff on the issue or PR and settles when its stage is done. Work until fixed and settled; keep conversations short for the sake of the context.

External contributors: larger changes need an issue first. PRs include test evidence and the human test checklist where hardware behavior is involved.
