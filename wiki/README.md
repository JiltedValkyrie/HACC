# HACC Wiki

Central hub for **HACC (Holly ACC2)** setup, real-hardware screenshots, language & node-graph documentation, recommended Dreamcast settings, console benchmarks, and licensing rules.

> **Important:** HACC is licensed work ([`../LICENSE`](../LICENSE)), **NOT MIT**. Projects must include or pin/fetch the complete HACC repository intact with attribution — never copy single files, headers, or snippets. See [License and Credit](license-and-credit.md) and [`../AGENTS.md`](../AGENTS.md).

## Wiki Pages

| Page | Purpose |
| --- | --- |
| [Setup](setup.md) | Zero-dep host tests, pinned Dreamcast demo dependencies (`make deps`), local checkouts, running via `dc-tool-ip` |
| [Screenshots](screenshots.md) | Retail Dreamcast (`Holly 2.42`) frame captures for all modes and anime fight acts |
| [Documentation](documentation.md) | 4-layer architecture (`core/`, `math/`, `effects/`, `graph/`), inline `hacc_asm(...)`, `.hacc` shaders, KOSMOS Designer nodes |
| [Recommended Settings](recommended-settings.md) | Proven RTT resolutions, silicon errata guardrails (`PVR-021`, `PVR-227`), parallel SH-4 overlap, `kosmaths` pairing |
| [Twin Sun Bloom Guide](twin-sun-bloom-guide.md) | Recommended settings, captures, and parallel `Holly 2.42` guide for native `640 x 480` Twin Sun Late Evening Sand Planet Bloom |
| [Benchmarks](benchmarks.md) | Measured `Holly 2.42` CPU/GPU timings (`15.29 ms` fight pipeline, `60 FPS` showcase, `E1..E8` ALU checks) |
| [License and Credit](license-and-credit.md) | Whole-repository-only rules, prohibited agent/human single-file copying, attribution lines, dependency terms |

## Quick Links

- AI agent / automated tool map: [llms.txt](llms.txt)
- Language & register ISA spec: [`docs/HACC_SPEC.md`](../docs/HACC_SPEC.md)
- Hardware arithmetic laws: [`docs/ARCHITECTURE.md`](../docs/ARCHITECTURE.md)
- Machine-readable KOSMOS Designer node catalog: [`tools/hacc_nodes.json`](../tools/hacc_nodes.json)
