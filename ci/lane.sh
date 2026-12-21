#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# One cell of the matrix (T279.1 D4, Kawari's ci/lane.sh in form): one step of one core's lane, run by its job in .github/workflows/matrix.yml.
#
#   ci/lane.sh <core id> <step>
#     vivado    the bitstream in the Vivado image (VIVADO_IMAGE, default trx64.toml [vivado] image; VIVADO_CACHE: a lasting Vivado cache) and
#               its entry folder $CI_VIVADO_OUT/<entry> (ENTRY: the dispatcher's entry). The local runner and the rented server run it.
#     fetch     the entry from its release into $CI_BIT_CACHE (ci/bits.py fetch): red with the way out when no release holds it
#     app       the app alone from the pinned SDK (tools/pack_core.sh --app-only): links without a bitstream
#     package   the app from the pinned SDK and the .cor with the fetched bitstream (tools/pack_core.sh)
#     deliver   $HANDOFF/deliver-<id>/: <id>.cor, <id>.elf, deliver.json (what the pre-release's manifest.json takes), SHA256SUMS
#     emu       the .cor's own app in ue2emu (tests/coreapp/emu/core_round.sh) with Gideon's public ROM folder (ci/emu_kit.sh)
# env: CI_HANDOFF, CI_BIT_CACHE, CI_EMU_ROMS_CACHE (a restored copy of the ROM folder), CI_BRANCH, CI_REF_TYPE.
set -euo pipefail
# shellcheck source=lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
id="${1:?usage: ci/lane.sh <core id> <step>}" step="${2:?usage: ci/lane.sh <core id> <step>}"
die() { echo "LANE RED: $id $step: $*" >&2; exit 1; }
say() { echo "=== $id $step: $*"; }
[[ "$id" =~ ^[a-z][a-z0-9_]{1,23}$ ]] && [ -f "$ROOT/cores/$id/core.toml" ] || die "no core cores/$id"
d="$HANDOFF/deliver-$id"
entry_dir() {
  local e; e="$(ls -d "${CI_BIT_CACHE:?CI_BIT_CACHE}/$id"-???????????????? 2>/dev/null | head -1)"
  [ -n "$e" ] && [ -f "$e/DONE" ] && [ -s "$e/$id.bit" ] || die "no fetched entry of $id in $CI_BIT_CACHE (step fetch)"
  printf '%s\n' "$e"
}

case "$step" in
  vivado)
    [[ "${ENTRY:-}" =~ ^$id-[0-9a-f]{16}$ ]] || die "ENTRY is '${ENTRY:-}', not an entry of $id (the dispatcher's output)"
    image="${VIVADO_IMAGE:-$(cfg vivado.image)}"
    docker image inspect "$image" > /dev/null 2>&1 || die "no image $image on this machine (vivado/build_image.sh; docs/upstream/runner-local.md)"
    cache="${VIVADO_CACHE:-$ROOT/.cache}"; mkdir -p "$cache"
    say "$ENTRY in $image, cache $cache"
    rc=0
    docker run --rm --init -u "$(id -u):$(id -g)" -e HOME=/tmp -e TRX_CACHE="$cache" -v "$ROOT:$ROOT" -v "$cache:$cache" -w "$ROOT" "$image" \
      nice -n 15 timeout "$(( $(cfg vivado.timeout_minutes) - 5 ))m" tools/build_core.sh "$id" || rc=$?
    [ "$rc" != 124 ] || say "timeout killed the build (exit 124); Vivado's log: build/$id/stage/host/build_$id/vivado.log"
    [ "$rc" = 0 ] || die "tools/build_core.sh exited $rc (build/$id/out/vivado.log)"
    python3 -I "$CI_CODE/ci/bits.py" stage "$id" --build "$ROOT/build/$id/out" --to "${CI_VIVADO_OUT:?CI_VIVADO_OUT}" --entry "$ENTRY" ;;
  fetch)
    python3 -I "$CI_CODE/ci/bits.py" fetch "$id" --out "${CI_BIT_CACHE:?CI_BIT_CACHE}" ;;
  app)
    "$ROOT/tools/pack_core.sh" "$id" --app-only ;;
  package)
    e="$(entry_dir)"; ver="$(cor_version "$id")"
    bitc="$(sed -n 's/^commit //p' "$e/key" | cut -c1-8)"
    say "$(basename "$e") (built from ${bitc:-?}), version $ver"
    rm -rf "$d"; mkdir -p "$d"
    "$ROOT/tools/pack_core.sh" "$id" --bit "$e/$id.bit" --version "$ver" --bit-commit "${bitc:-unknown}" --out "$d/$id.cor"
    cp "$ROOT/build/$id/$id.elf" "$d/$id.elf" ;;
  deliver)
    e="$(entry_dir)"
    [ -s "$d/$id.cor" ] && [ -s "$d/$id.elf" ] || die "no $id.cor and $id.elf (step package)"
    python3 -I - "$ROOT" "$id" "$d" "$e" "$(git -C "$ROOT" rev-parse HEAD)" "$(cor_version "$id")" <<'PY'
import hashlib, json, os, sys
root, cid, d, e, commit, ver = sys.argv[1:]
sys.path.insert(0, os.path.join(root, "tools"))
import trx64cfg
def sha(p): return hashlib.sha256(open(p, "rb").read()).hexdigest()
# the SDK that was built (tools/sdk_pin.py --fetch writes .sdk/BUILT.json): the pin's, or the trial's of trx64.toml [sdk] release
built = os.path.join(root, ".sdk", "BUILT.json")
if not os.path.exists(built):
    sys.exit("LANE RED: %s deliver: no .sdk/BUILT.json: the SDK of the build is not known (tools/sdk_pin.py --fetch runs before the build)" % cid)
pin = json.load(open(built))
c = trx64cfg.core(cid)
json.dump({"core": cid, "name": c["name"], "commit": commit, "version": ver,
           "bitstream": {"entry": os.path.basename(e), "release": open(os.path.join(e, "DONE")).read().strip(),
                         "sha256": sha(os.path.join(e, cid + ".bit"))},
           "sdk": {k: pin.get(k, "") for k in ("sdk_version", "sdk_release", "sdk_repository", "source_commit", "sdk_tarball_sha256")}},
          open(os.path.join(d, "deliver.json"), "w"), indent=2, sort_keys=True)
PY
    (cd "$d" && sha256sum "$id.cor" "$id.elf" deliver.json | tee SHA256SUMS) ;;
  emu)
    [ -s "$d/$id.cor" ] && [ -s "$d/$id.elf" ] || die "no $id.cor and $id.elf (the artifact deliver-$id)"
    (cd "$d" && sha256sum -c --quiet SHA256SUMS) || die "the artifact deliver-$id does not match its SHA256SUMS"
    sdk_ready || die "no SDK (tools/sdk_pin.py --fetch)"
    kit="$HANDOFF/emu-kit"; roms=()
    [ -z "${CI_EMU_ROMS_CACHE:-}" ] || [ ! -d "$CI_EMU_ROMS_CACHE" ] || roms=(--roms "$CI_EMU_ROMS_CACHE")
    "$CI_CODE/ci/emu_kit.sh" "$kit" ${roms[@]+"${roms[@]}"}
    [ -z "${CI_EMU_ROMS_CACHE:-}" ] || [ -d "$CI_EMU_ROMS_CACHE" ] || cp -R "$kit/roms" "$CI_EMU_ROMS_CACHE"
    rc=0; UE2EMU_ROMS="$kit/roms" "$ROOT/tests/coreapp/emu/core_round.sh" "$id" "$d/$id.cor" "$d/$id.elf" "$HANDOFF/emu-$id" || rc=$?
    [ "$rc" = 0 ] || die "tests/coreapp/emu/core_round.sh exited $rc (77: nothing ran)" ;;
  *) die "no step $step (vivado, fetch, app, package, deliver, emu)" ;;
esac
say "green"
