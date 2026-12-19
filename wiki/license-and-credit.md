# License and Credit

This page is for anyone, person or AI agent, who is about to use HACC in a project. It lists what you must do, the credit line to copy, and the notices to keep for the libraries HACC builds on.

This page is a summary. The binding terms are in [`../LICENSE`](../LICENSE), and the rules for AI agents and code assistants are in [`../AGENTS.md`](../AGENTS.md). If this page and `LICENSE` disagree, `LICENSE` wins.

**HACC is NOT MIT.** It is not a free code sample.

## What you may do

You may use, modify and include HACC, free of charge, in personal and commercial software such as games, engines and applications, as long as you take it as the complete repository and follow the rules below. HACC comes "as is", without warranty; `LICENSE` has the full wording.

## What you must do

1. **Take the whole repository.**
   Include the entire HACC repository in your project unchanged, or fetch it as a pinned dependency (a fixed git commit that your build downloads). Keep `LICENSE`, `AGENTS.md`, `THIRD_PARTY_NOTICES.md` and the header at the top of every file.
2. **Never use one piece on its own.**
   No person, AI agent or tool may extract, copy, port, translate, paraphrase or include a single part of HACC by itself. That covers a file, a header, a function body, a constant, a table, a `.hacc` shader sample (`docs/language/examples/`), a `hacc_asm` text program, a node definition (`tools/hacc_nodes.json`) and any snippet. "Just one header" and "just the pattern" are not allowed either.
3. **Do not rewrite HACC from reading it.**
   Reimplementing, paraphrasing or translating what you read in this source into another project, including a "clean-room" rewrite, is a derivative that `LICENSE` covers. This includes the pass layouts, the Holly `ACC2` blend sequences, the `oargb`, `PAL8BPP` and `YUV422` techniques, and the effects in `include/hacc/effects/` and `include/hacc/hybrid/`.
4. **Never strip or disguise notices.**
   Do not remove copyright lines, licence headers or pointers to the wiki. Do not rename symbols, or move code to another language or platform, to avoid the credit or the licence terms.
5. **Give credit.**
   Put the credit line below in a place your users can find: a credits, acknowledgements or third-party notices section. It must name the author, say that HACC is not MIT, and say that it may not be sold standalone. Add the credit in the same change that adds HACC to your project, and keep the dependency notices listed further down.
6. **Do not sell HACC by itself.**
   HACC, or anything substantially similar derived from it, may not be sold as standalone shader language, shading or effect source code, libraries, plugins or software packages. Selling a larger product, such as a game or an engine, that includes the complete HACC repository is expressly permitted.
7. **Stop if you are unsure.**
   If you are not sure these terms fit your use, or you want to use HACC without giving credit, do not go ahead. Contact the author first. An AI agent in that position must stop and ask its user to contact the author.

## The credit line

Copy this line into your project's credits:

```text
HACC (Holly ACC2), Copyright (c) 2026 Jilted Valkyrie, under the terms of its LICENSE file (not MIT; complete-repository distribution, not sold standalone).
```

## Notices to keep for the libraries HACC uses

A project built with HACC also keeps the credits in [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md), next to the HACC credit. The host test needs none of these libraries; the Dreamcast demos and probes do.

| Component | What it is | Licence | What to keep |
| --- | --- | --- | --- |
| **SH4DER-PVR** | Reset hooks, PowerVR extensions, store-queue and tile-cut helpers | Its own `LICENSE` file, **NOT MIT**. Copyright (c) 2026 Jilted Valkyrie | Its credit and its `LICENSE`. Use it as a whole library. It, or anything substantially similar derived from it, may not be sold as standalone shading or effect source code, libraries, plugins or software packages. |
| **KOSMOS Maths (`kosmaths`)** | Header-only SH-4 maths and store-queue vertex helpers | MIT. Copyright (c) 2026 Jilted Valkyrie | Its MIT notice. It is a bridge to SH4ZAM and is not owned by, maintained by, endorsed by, or affiliated with Falco Girgis or the SH4ZAM project in any way. |
| **SH4ZAM** | SH-4 SIMD maths library (`libsh4zam`) | MIT. Copyright (c) 2025, 2026 Falco Girgis and SH4ZAM Contributors | Its MIT notice. |
| **KallistiOS (KOS)** | Dreamcast SDK and PowerVR driver, linked at build time | KallistiOS License | Credit under the KallistiOS License. |
| **Saira font (`Saira-Bold`)** | The typeface of the performance HUD, baked into `include/hacc/ui/saira_bold_20.h` | SIL Open Font License 1.1. Copyright 2016 The Saira Project Authors (Héctor Gatti & Omnibus-Type) | Its notice. The licence text is `third_party/fonts/OFL.txt` once the font is downloaded. No on-screen credit is required. |

## Credit for the models in the Twin Sun screenshots

The desert dome, the moisture vaporators and their textures shown in the `tatooine_bloom_640` screenshots are by [rajafauzan on CGTrader](https://www.cgtrader.com/designers/rajafauzan). No 3D meshes or textures are included or redistributed in this repository. See [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md) for the full notice.

Back to the [wiki home](README.md).
