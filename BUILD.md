# Build VIC-20

Linux on x86-64, docker, and your own `vivado-env:2024.1` image (Vivado 2024.1 is not redistributable:
[docs/upstream/runner-local.md](docs/upstream/runner-local.md#the-vivado-env-image)).

```
tools/build_local.sh vc20
```

builds the bitstream, the app and `build/<id>/<id>.cor`, and prints WNS, the size and the SHA-256 of the `.cor`. Details:
[docs/upstream/build-local.md](docs/upstream/build-local.md).

- `tools/build_core.sh <id> --stage-only` writes the stage `build/<id>/stage`: the files of `cores/<id>/stage.toml` and the core's folder, in the tree
  shape of TRX64U MultiCore. Nothing is fetched.
- `cores/<id>/build.tcl` holds the build variant and runs `cores/<id>/mono/build_mono.tcl`, the script that reads the sources and routes the design.
  A new source file is named there (or in the Tcl list it sources); a file outside the core's folder also gets a line in `stage.toml`.
- `tools/pack_core.sh <id> --app-only` links the app without Vivado. `ci/lint.sh core:<id>` checks the ports, the stage and the app against the pinned
  SDK and runs the app's tests.

## In the pipeline

Every push runs lint, the app, the `.cor` and the emulator round ([docs/upstream/pipeline.md](docs/upstream/pipeline.md)). Vivado runs on a rented
server (`trx64.toml` `[vivado] host = "ephemeral"`), and only when no release holds the bitstream of the current sources.
