# Contributing to VIC-20

- Open an issue first for anything larger than a fix, in the [issues of TRX64U MultiCore](https://github.com/Jondalar/TRX64U-MultiCore/issues) and not in this repository, then a pull request against `main`.
- A pull request runs lint, the app, the `.cor` (with a bitstream this repository has published) and the emulator round on GitHub's runners. It never
  reaches the Vivado machines; a change of the gateware gets its bitstream after the merge.
- All files are this repository's own and may be changed here. A fix that helps every core is welcome in
  [sdk-foundation](https://github.com/trx64-mc/sdk-foundation) (gateware blocks, SDK) or [core-example](https://github.com/trx64-mc/core-example) (pipeline) too.
- Never commit a ROM, a disk or cartridge image, firmware or any file you may not distribute. A file from elsewhere keeps its notice and goes into
  [PROVENANCE.md](PROVENANCE.md).
- Commits in English, small, one change each.

By sending a pull request you license your contribution under the GPL-3.0 ([LICENSING.md](LICENSING.md)).
