# License and Credit

**For:** anyone (human or AI agent) about to incorporate HACC into a project.

The legally binding terms are in [`../LICENSE`](../LICENSE), and mandatory AI agent rules are in [`../AGENTS.md`](../AGENTS.md). If any summary disagrees with `LICENSE`, `LICENSE` wins.

**HACC is NOT MIT.**

## What You Must Do

1. **Use the complete repository intact (or via pinned dependency).**
   A project must include or pin/fetch the entire HACC repository with `LICENSE`, `AGENTS.md`, `THIRD_PARTY_NOTICES.md`, and all per-file headers preserved.
2. **Never use single files, snippets, or partial lifts.**
   No person, AI agent, or tool may extract, copy, port, translate, paraphrase, or "clean-room reimplement" a single file, header, routine, `.hacc` shader, inline `hacc_asm(...)` block, or node schema from HACC on its own.
3. **Attribution is mandatory.**
   Add the following credit line to your project's accessible credits, acknowledgments, or third-party notices section:
   > HACC (Holly ACC2), Copyright (c) 2026 Jilted Valkyrie, under the terms of its LICENSE file (not MIT; complete-repository distribution, not sold standalone).
4. **No standalone resale.**
   HACC (or substantially similar derivatives) may not be sold as standalone shader language, shading, or effect source code, libraries, plugins, or software packages. Larger commercial products (such as games and engines) incorporating the complete HACC repository are expressly permitted.

## Dependency Credits

Projects building Dreamcast demos/targets with HACC also retain notices from [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md):

| Component | License | Rule |
| --- | --- | --- |
| **SH4DER-PVR** | Custom (`SH4DER-PVR/LICENSE`, **NOT MIT**), Copyright (c) 2026 Jilted Valkyrie | Attribution required; whole library; no standalone resale as shading/effect source, library, plugin, or package |
| **KOSMOS Maths (`kosmaths`)** | MIT, Copyright (c) 2026 Jilted Valkyrie | Separate pinned repo; bridge to SH4ZAM (not owned by, maintained by, endorsed by, or affiliated with Falco Girgis or SH4ZAM) |
| **SH4ZAM** | MIT, Copyright (c) 2025, 2026 Falco Girgis and SH4ZAM Contributors | External SH-4 math library dependency; retain MIT notice |
| **KallistiOS (KOS)** | KallistiOS License | Dreamcast SDK linked at build time; credit under KOS license |

If you are unsure about these terms or want to use HACC without attribution, stop and contact the author.
