# Contributing to VPCommunity

Thank you! Every contribution helps, even a typo fix or a test report.

## Get the code and build
```bash
git clone -b vpcommunity https://github.com/tm1992v-commits/vpcommunity.git
```
Then follow [BUILD.md](BUILD.md). Read [ARCHITECTURE.md](ARCHITECTURE.md) to find your way.

## Propose a change
1. Fork this repository and create a branch from `vpcommunity`: `git checkout -b fix-something`.
2. Keep one change per pull request, and explain *what* and *why* in a few lines.
3. Build and test it (say on which OS/hardware, and with which tables).
4. Sign off your commits (`git commit -s`), [Developer Certificate of Origin](https://developercertificate.org/):
   you confirm that you have the right to submit the code under the project license.
5. Open a pull request against the `vpcommunity` branch.

The `master` branch mirrors upstream VPX: do not send changes there.

## Report a bug / ask for a feature
Open an issue with the templates. Include OS, hardware, VPCommunity version (release or commit), steps, and logs
(`vpx.log`, `vpinball.log`).

## Rules
- **License:** new files start with `// license:GPLv3+`; your changes are GPL-3.0-or-later. Do not touch the license
  header of upstream files.
- **Copyright:** never add tables, images, sounds, videos, ROMs or code you do not have the right to share. Use your
  own tables or freely licensed ones in screenshots and tests.
- **AI tools** are welcome here, but say what you used them for, and test what they produce.
- Be kind: [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## Changes useful to upstream VPX
If a fix is useful to official VPX too, you can propose it upstream, following **their** rules in
[CONTRIBUTING_VPX.md](CONTRIBUTING_VPX.md). Note that VPX does not accept contributions made entirely by AI.
