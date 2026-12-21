# The registry

TRX64U MultiCore lists published cores in a registry: the GitHub repository [`trx64-mc/registry`](https://github.com/trx64-mc/registry)
with one TOML entry per core. The host menu reads its index and loads a core from the release asset the entry names, by its SHA-256.
The registry holds no `.cor`: your core stays a release asset of your own repository (or of any other GitHub release; where the file lies
does not matter, the SHA-256 is what the board trusts).

## Register once

In your fork of this repository, on your machine, with the GitHub CLI `gh` logged in:

```
python3 tools/register.py
```

It makes an ed25519 signing key, opens GitHub's page for a new classic token with the scopes filled in (you make the token and paste it; it
is not shown), sets the secrets `REGISTRY_TOKEN` and `REGISTRY_SSH_KEY` and the variable `REGISTRY_SSH_PUB` in your repository, sets
`[registry] publish = true` and `maintainer = <your login>` in `trx64.toml`, with the registry's current name `trx64-mc/registry` (commit that), starts the workflow
`.github/workflows/registry-register.yml` and deletes the private key from your machine. It refuses to run in the example itself.

The workflow reads the pushed `trx64.toml`, so commit and push the change first: the script stops and says so when the file on GitHub differs, and you start the workflow yourself with `gh workflow run registry-register.yml`.

The workflow (`tools/registry_register.py`) forks the registry into your account when you have no fork and opens a pull request that adds a
`[[maintainer]]` table to the registry's `maintainers.toml`: your login (the token's) and the public key. The table is code-owned: the
registry's team reviews and merges it. A re-run reuses the open pull request. You register once per account, not per core: no core id is
registered. Your first signed entry takes an id that is free (no entry yet, and not in the registry's `core-ids.toml`, which names the
person of an id); from then on the entry's `maintainer` field holds it. Once registered, you may also append lines `<id> = "<your login>"`
at the end of `core-ids.toml` yourself (a pull request that the registry merges by itself) to hold an id before its first release.

## Every build of `main` is checked first

A push to a branch of `[releases] publish_refs` (default `main`) runs the job `registry_check` of `pipeline.yml`: it calls the registry's
`publish-entry.yml` with `cor-artifact: deliver-*`, so the registry's own checks run on the `.cor` files this build made (the artifacts
`deliver-<id>`), as a dry run that opens nothing and needs no secret. A `.cor` the registry would refuse (its manifest, the bitstream's
IDCODE, the hooks, a version that is not SemVer) turns that run red, before a tag `v<x.y.z>` exists. The written entries are the run's
artifact `registry-entries`. The check runs whether `[registry] publish` is on or not. The registry's `.cor` check takes its tools from
the newest SDK release at each run, not from the commit in the `uses:` line.

## Every `v*` tag publishes by itself

With `[registry] publish = true`, the push of a tag `v<x.y.z>` runs, after the full release (a tag's release is not a pre-release:
`ci/release.py`), the job `registry` of `pipeline.yml`. It does not hold the publish code: it calls the registry's one reusable workflow,
`trx64-mc/registry/.github/workflows/publish-entry.yml`, pinned to a commit. The code lives in the registry; a fork changes nothing but
its secrets and `trx64.toml`. The job `registry_config` reads `[registry]` (publish, maintainer, and with `state = "maintained"` every
core of `[fork] cores` as maintained, and `listed`, which it hands on as `<id>=<value>` for every core of `[fork] cores`, empty for `stable`) and hands it to the call.

The registry's workflow reads the published release, downloads every `.cor`, checks it against GitHub's digest and `SHA256SUMS`, writes
`cores/<id>.toml` from the `.cor`'s manifest (id, name, version, IDCODE; the part from the IDCODE; URL, size and SHA-256 from the asset),
runs the registry's own checks, signs the entries with `REGISTRY_SSH_KEY`, forks the registry into your account with `REGISTRY_TOKEN`
when needed and opens the pull request. The release carries no `registry-entry.json` any more. The call passes the secrets by name
(`REGISTRY_APP_KEY`, `REGISTRY_TOKEN`, `REGISTRY_SSH_KEY`) and the variable `REGISTRY_APP_ID` as an input: `secrets: inherit` does not
reach a workflow of another owner. Its inputs and the registry's own rules are in the registry's README, "Publish from your release
workflow". The commit in the `uses:` line is upstream's: upstream moves it, and your fork takes it by merging a release tag ([updates.md](https://github.com/trx64-mc/core-example/blob/main/docs/upstream/updates.md)).
The registration (`tools/register.py`) reads `[registry] repository`; the publish call always goes to `trx64-mc/registry`.

## What lands in the registry, and the two ways

An entry is `cores/<id>.toml` (id, name, kind `core`, state, maintainer, repository, and per part `[t50]` / `[t100]` the version, the
asset's URL, size, SHA-256 and IDCODE) and its `.sig`. `repository` is only the project page. The registry's checks download the file and
compare size and SHA-256 and run `cor_pack.py check` on it.

- **Way 1, the team merges.** Before you are in `maintainers.toml`, or when an entry is unsigned or does more than the way-2 rules allow,
  the pull request waits for the registry's team.
- **Way 2, merged by itself.** Once the registration is merged, the registry's workflow merges your pull request when the checks are green,
  the signature verifies against your key, every id is yours or free and none is of the kind `host`. A pull request holds at most 10 entries.

`maintainers.toml`, the scripts and the workflows of the registry are always the team's.

## A fork whose pipeline stays off

A fork that builds and releases by hand but keeps Actions on for the registration turns off the two workflows that start by themselves,
once, in the fork:

```
gh workflow disable pipeline.yml       # every push, tag and pull request
gh workflow disable vivado-sweep.yml   # every hour
```

`registry-register.yml` starts only by hand and stays usable; `gh workflow enable <file>` turns a workflow on again. With `pipeline.yml`
off, a `v*` tag calls nothing: publish the entry from a caller workflow of your own (the registry's README, "Publish from your release
workflow") or open the pull request by hand (way 1).

## The token

`REGISTRY_TOKEN` must be a **classic** personal access token with the scopes `public_repo` and `workflow`. A fine-grained token cannot open a pull
request in a repository whose owner you are not a member of (GitHub documents this); only a classic token with `public_repo` can.
`workflow` lets your fork of the registry follow a change of the registry's workflow files: without it GitHub refuses that sync, and the
branch of an entry may be refused too (registry #26). With `workflow` the token may also change the workflow files of every public
repository of your account: keep it in the secret only.
`tools/register.py` rejects a fine-grained token (it starts with `github_pat_`). The token is of your account: the pull requests
come from you.

## Renew a key or a token

Run `python3 tools/register.py` again. It always makes a new key and asks for a new token, replaces the secrets and the variable, and
starts the registration workflow (once `trx64.toml` is pushed). From that moment your repository signs with the new key, but the registry
still holds the old one: the workflow opens a pull request that replaces the key in your table, and until the team merges it, way 2 is off
and your entries wait for the team (way 1). A renewed token alone needs no merge, but the script makes a new key too; when the workflow
finds your table with the same key, it opens nothing. A lost or leaked key: run the script, and tell the team if the leak matters
before the merge. Taking your table out of `maintainers.toml` ends way 2.

## Settings

| `trx64.toml` `[registry]` | Meaning |
|---|---|
| `publish` | `true` once registered: a `v*` tag opens the entry's pull request. `tools/register.py` sets it. |
| `repository` | `trx64-mc/registry` |
| `maintainer` | your GitHub login, as the registry's `maintainers.toml` names you. `tools/register.py` sets it. |
| `state` | `maintained` (every core of `[fork] cores` is passed as maintained) or `experimental`; `orphaned` is the registry's |
| `listed` | `stable` (default), `test` or `hidden`: whether the board lists the entry of every core of `[fork] cores`; the host's F5 Download shows stable ones, test ones only on request, hidden ones never. |

| Name | Kind | Set by |
|---|---|---|
| `REGISTRY_TOKEN` | secret | `tools/register.py` |
| `REGISTRY_SSH_KEY` | secret | `tools/register.py` |
| `REGISTRY_SSH_PUB` | variable | `tools/register.py` (the registration workflow) |
| `REGISTRY_APP_ID`, `REGISTRY_APP_KEY` | variable, secret | only for an organization's GitHub App; a personal maintainer leaves them empty |
