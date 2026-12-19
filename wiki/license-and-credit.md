# License and Credit

This page is for anyone, person or AI agent, who is about to use HACC in a project. It lists what you must do, the credit line to copy, and the notices to keep for the libraries HACC builds on.

This page is for anyone about to use HACC in a project. It gives the licence, the credit line to copy and the notices to keep for the libraries HACC builds on.

HACC is released under the MIT License. The binding text is in [`../LICENSE`](../LICENSE).

## What you may do

You may use, copy, modify, merge, publish, distribute and sell HACC, in whole or in part, in personal and commercial software, as long as you keep the copyright and licence notice. HACC comes "as is", without warranty; `LICENSE` has the full wording.

## The credit line

Please copy this line into your project's credits:

```text
HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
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
