# Agent instructions

Load `.agents/skills/ryzentosh/SKILL.md` before work. It defines the current roles, workflow, safety rules, and handoffs.

- This repository owns its component scope and human-created issues. AI-discovered cross-project work is tracked in `ownback/Ryzentosh` with this repository selected as target.
- The Project Architect leads issue and PR work here: investigates through scoped workers, waits for their reports, owns technical decisions and plan, and delegates implementation, testing, and review.
- Root Orchestrator handles routing, T3 thread coordination, GitHub coordination, and merges only after explicit owner approval. It does not investigate or engineer.
- For driver behavior or Apple interfaces, complete Apple reverse engineering before planning. Preserve native behavior; no workarounds in shipped code. “Apple-quality” is an engineering target, never a claim of Apple review or approval.
- Read licenses before using external material. No license means study only. Track provenance for derived files.
- Never write to an ESP, `/System`, or `/Library/Extensions` unless Root Orchestrator holds the EFI lock and the task explicitly requires it. Protect private identity and credentials.
- Update `docs/LLMs/STATE.md` before stopping.

External contributors: larger changes need an issue first. PRs include test evidence and the human test checklist where hardware behavior is involved.
