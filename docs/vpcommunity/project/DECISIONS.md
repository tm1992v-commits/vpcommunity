# Decisions still valid

Only decisions stated in the repository files. When one changes, edit its row (do not keep dead rows here).

| ID | Date | Decision | Reason | Source |
|---|---|---|---|---|
| D1 | 2026-11 | Source only: no prebuilt binaries or release downloads | Only the source is published; builds follow the older VPX license that forbids commercial use (see D2) | README.md ("How to get it"), commit 09d6e98 |
| D2 | 2026-11 | Fork changes are GPL-3.0-or-later; new files start with `// license:GPLv3+` | Upstream VPX is mixed-license; only GPL-headed files can carry our work | README.md (License), CONTRIBUTING.md (Rules) |
| D3 | 2026-11 | Upstream license headers are never touched | Keep upstream copyright and licensing intact | CONTRIBUTING.md (Rules), THIRD_PARTY_NOTICES.md |
| D4 | 2026-11 | Exception: `src/core/Settings_properties.inl` has no license line and follows the VPX license | It is a settings list with no header; we only added Export 2D settings | README.md (License) |
| D5 | 2026-11 | Keep VPX's original layout and build system (CMake, `platforms/<platform>/external.sh`) | The fork is VPX plus additions; the unchanged build system is stated in BUILD.md | BUILD.md, ARCHITECTURE.md |
| D6 | 2026-11 | Upstream README and CONTRIBUTING kept as `README_VPX.md` and `CONTRIBUTING_VPX.md` | Preserve upstream text; ours take the standard names | README.md, CONTRIBUTING.md |
| D7 | 2026-11 | Fork scripts live in `scripts/vpcommunity/`; pictures in `docs/vpcommunity/` | Fork files are kept apart from upstream ones | ARCHITECTURE.md, THIRD_PARTY_NOTICES.md |
| D8 | 2026-11 | `vpcommunity` is the working branch; `master` mirrors upstream | Our changes can be listed with `git diff 5779a6f vpcommunity -- src make` | CONTRIBUTING.md, ARCHITECTURE.md |
| D9 | 2026-11 | Only the drawing is replaced; VPX physics, script, sounds and events stay unchanged | Real table behaviour must be kept | ARCHITECTURE.md ("The idea"), README.md |
| D10 | 2026-11 | No third-party code, library or asset added by the fork | Avoid new license risk | THIRD_PARTY_NOTICES.md |
| D11 | 2026-11 | Public texts in English; Italian only in `*.it.md` files; Italian step names and JSON keys kept for compatibility | Existing exported folders use them | ARCHITECTURE.md (glossary), README.md |
| D12 | 2026-11 | Contributions need DCO sign-off (`git commit -s`); AI use is allowed but must be declared and tested | Right to submit code; transparency | CONTRIBUTING.md |
| D13 | 2026-11 | No tables, images, sounds, ROMs or code of third parties without the right to share them; screenshots only from own or freely licensed tables | Copyright | CONTRIBUTING.md, README.md (License) |
| D14 | 2026-11 | We make no "Linux support" claim and no full license-compliance claim beyond upstream declarations | Honesty about what was verified | README.md, THIRD_PARTY_NOTICES.md |
| D15 | 2026-11 | AI-written work is declared openly; upstream VPX does not accept AI-only contributions, so upstreaming needs human review | Transparency and upstream rules | README.md, ROADMAP.md, CONTRIBUTING.md |
