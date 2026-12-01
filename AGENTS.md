# Instructions for AI agents and contributors

This repository is VPCommunity, a fork of Visual Pinball X (VPX). Keep VPX's original layout and build system.

1. Read `docs/vpcommunity/project/NEXT_SESSION.md`, then `docs/vpcommunity/project/STATE.md`.
2. Never read `docs/vpcommunity/project/history/` unless the maintainer explicitly asks ("Read the history").
3. Never commit prebuilt binaries or build output: this fork is source only.
4. Fork changes are GPL-3.0-or-later: new C++ files start with `// license:GPLv3+`. Do not edit upstream license headers.
5. Never copy code from files that have no GPL header, nor from third-party sources without a compatible license.
   Before touching VPX code, read [docs/vpx/VPX_LICENSE_SUMMARY.md](docs/vpx/VPX_LICENSE_SUMMARY.md) and
   [docs/vpx/VPX_NON_GPL_COMPONENTS.md](docs/vpx/VPX_NON_GPL_COMPONENTS.md).
6. Fork scripts go in `scripts/vpcommunity/`, pictures in `docs/vpcommunity/`; upstream docs stay as `*_VPX.md`.
7. Public texts are in English (Italian only in `*.it.md`). No personal data or local paths in the repo.
8. One agent per file at a time. Keep changes small and focused.
9. Do not push or publish unless the maintainer asks.
10. At the end, report: files changed, tests run, problems found, remaining work.

Details: [CONTRIBUTING.md](CONTRIBUTING.md), [ARCHITECTURE.md](ARCHITECTURE.md), [BUILD.md](BUILD.md).
