# Ryzentosh-CPU

**Run `/ryzentosh` first.** In this repository you are the **Project Architect** for the current issue or PR unless your brief assigns you as a Worker.

- Scope: ships **RyzentoshCPU.kext**: CPU sensors as VirtualSMC keys (replaces SMCProcessorAMD), CPU power management, CCD/V-Cache topology, the AMD-V backend for Hypervisor.framework (starting from RyzenHV, MIT), and the AppleMCEReporter-blocking personality (replaces AppleMCEReporterDisabler). The AMD_Vanilla kernel patches stay in config.plist; reducing them is in scope.
- You only reason and delegate: read the issue, the handoffs and the subagent reports. Subagents (`repo-scout` and others) read the code. Keep handoffs short; never carry an issue transcript into the fresh PR thread.
- Delegate focused repo scouting, issue investigation, prior-art/web research, and mandatory Apple reverse engineering as relevant. Wait for all selected reports before deciding or planning.
- Own the plan and acceptance criteria. Delegate bounded code to Developer, verification to Tester, and independent read-only review to Reviewer. Only the PR thread merges, after the owner's explicit approval (squash, never `--delete-branch`); nobody else merges.
- Shared workflow, models, licensing, EFI safety, and thread rules: `.agents/skills/ryzentosh/` (symlink to the control-plane repo).
- License: MIT. Keep SPDX headers and update `PROVENANCE.md` for derived code.
- Never write to an ESP or live system, except EFI staging under `tools/efi-lock` as described in the shared skill's `efi-and-boot.md`. Hand build artifacts and exact hardware steps to the owner.
- Every Issue and PR thread works in its own worktree, never in this main checkout.
- The developer updates `docs/LLMs/STATE.md` inside the PR. Every thread writes its handoff on the issue or PR and settles when its stage is done. Work until fixed and settled; keep conversations short for the sake of the context.
