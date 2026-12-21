#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Register the maintainer of this repository at the TRX64U MultiCore registry (MultiCore T239.4.5 D12). Run it once, on your machine, in
your own fork (or copy) of the example; it needs the GitHub CLI `gh`, logged in, and `ssh-keygen`.

    python3 tools/register.py

1. checks that `gh` is logged in and that this repository is not the example itself;
2. makes an ed25519 signing key in a temporary folder;
3. opens GitHub's page for a new classic token with the scopes public_repo and workflow filled in, and reads the token you paste (not shown, not stored
   anywhere but in the secret);
4. sets the repository secrets REGISTRY_TOKEN and REGISTRY_SSH_KEY and the repository variable REGISTRY_SSH_PUB;
5. sets [registry] publish = true and maintainer = <your login> in trx64.toml, the registry's current name included (you commit that);
6. starts the registration workflow, which opens the pull request that adds your login and public key to the registry's maintainers.toml
   (once per account: a new core needs no registration, its first signed entry takes a free id);
7. deletes the private key from your machine. A lost key is replaced by running this script again.
"""
import getpass
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.parse
import urllib.request
import webbrowser

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "ci"))
import trx64cfg  # noqa: E402

THE_EXAMPLE = ("trx64-mc/core-example", "jondalar/trx64u-mc-coreexample")
WORKFLOW = "registry-register.yml"
REGISTRY_HEADER = re.compile(r"^\s*\[registry\]\s*(#.*)?$")


def die(msg):
    raise SystemExit("register: " + msg)


def gh(args, stdin=None, check=True):
    r = subprocess.run(["gh"] + args, input=stdin, capture_output=True, text=True, cwd=ROOT)
    if check and r.returncode != 0:
        die("gh %s: %s" % (" ".join(args[:2]), r.stderr.strip() or r.stdout.strip()))
    return r


def set_registry_keys(text, maintainer):
    """trx64.toml's text with publish = true and maintainer = "<login>" in [registry]; comments and every other line stay."""
    lines = text.splitlines(keepends=True)
    start = next((n for n, ln in enumerate(lines) if REGISTRY_HEADER.match(ln)), None)
    if start is None:
        return text + ("" if text.endswith("\n") or not text else "\n") + '\n[registry]\npublish = true\nmaintainer = "%s"\n' % maintainer
    end = next((n for n in range(start + 1, len(lines)) if lines[n].lstrip().startswith("[")), len(lines))
    want = {"publish": "publish = true\n", "maintainer": 'maintainer = "%s"\n' % maintainer}
    for n in range(start + 1, end):
        for k in want:
            if want[k] and re.match(r"^%s\s*=" % k, lines[n]):
                lines[n], want[k] = want[k], None
    at = start + 1
    for k, v in want.items():
        if v:
            lines.insert(at, v)
            at += 1
    return "".join(lines)


def scopes_ok(header):
    """The X-OAuth-Scopes header of a classic token: public_repo, or repo (which holds it), and workflow are among the scopes. workflow lets
    the maintainer's fork of the registry follow a change of the registry's workflow files (registry #26 item 12)."""
    have = {s.strip() for s in (header or "").split(",")}
    return ("public_repo" in have or "repo" in have) and "workflow" in have


def whoami(token):
    """(login, X-OAuth-Scopes header) of a token, from GET /user."""
    base = os.environ.get("GITHUB_API_URL", "https://api.github.com").rstrip("/")
    req = urllib.request.Request(base + "/user", headers={"Authorization": "Bearer " + token, "Accept": "application/vnd.github+json",
                                                          "User-Agent": "trx64-core-register"})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.load(r)["login"], r.headers.get("X-OAuth-Scopes", "")


def token_url(repo):
    return "https://github.com/settings/tokens/new?" + urllib.parse.urlencode({"scopes": "public_repo,workflow", "description": "TRX64 registry (%s)" % repo})


def main(argv):
    if argv:
        raise SystemExit(__doc__)
    if shutil.which("gh") is None or shutil.which("ssh-keygen") is None:
        die("the GitHub CLI `gh` and `ssh-keygen` are wanted")
    if gh(["auth", "status"], check=False).returncode != 0:
        die("`gh` is not logged in: run `gh auth login`")
    login = gh(["api", "user", "--jq", ".login"]).stdout.strip()
    repo = gh(["repo", "view", "--json", "nameWithOwner", "--jq", ".nameWithOwner"]).stdout.strip()
    if not repo or repo.lower() in THE_EXAMPLE:
        die("run this in your own fork or copy of the example, not in the example itself")
    print("register: %s registers at the registry from the repository %s (one key for every core of this account)" % (login, repo))
    with tempfile.TemporaryDirectory() as td:
        k = os.path.join(td, "key")
        r = subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "trx64-registry-" + login, "-f", k], capture_output=True, text=True)
        if r.returncode != 0:
            die("ssh-keygen: " + r.stderr.strip())
        pub = open(k + ".pub").read().strip()
        priv = open(k).read()
        url = token_url(repo)
        print("register: a page opens in your browser: create the token there (classic, scopes public_repo and workflow, no other scope), copy it.")
        print("          If no page opens: " + url)
        webbrowser.open(url)
        token = getpass.getpass("Paste the token (it is not shown): ").strip()
        if token.startswith("github_pat_"):
            die("that is a fine-grained token: it cannot open a pull request in the registry of another owner. Make a classic one.")
        if not token:
            die("no token")
        try:
            who, scopes = whoami(token)
        except (OSError, ValueError, KeyError):
            die("GitHub does not accept that token")
        if who.lower() != login.lower():
            die("the token is of %s, `gh` is logged in as %s" % (who, login))
        if not scopes_ok(scopes):
            die("the token has the scopes %r: public_repo or workflow is missing. Make a classic token with the scopes public_repo and workflow." % scopes)
        gh(["secret", "set", "REGISTRY_TOKEN", "--repo", repo], stdin=token)
        gh(["secret", "set", "REGISTRY_SSH_KEY", "--repo", repo], stdin=priv)
        gh(["variable", "set", "REGISTRY_SSH_PUB", "--repo", repo, "--body", pub])
    print("register: secrets REGISTRY_TOKEN, REGISTRY_SSH_KEY and variable REGISTRY_SSH_PUB are set in %s; the private key is deleted here" % repo)
    p = trx64cfg.path()
    old = open(p).read()
    new = trx64cfg.registry_current(set_registry_keys(old, login))
    if new != old:
        with open(p, "w") as f:
            f.write(new)
    print("register: trx64.toml [registry] publish = true, maintainer = %s: commit and push it (git add trx64.toml)" % login)
    pushed = gh(["api", "-H", "Accept: application/vnd.github.raw", "repos/%s/contents/trx64.toml" % repo], check=False)
    if pushed.returncode != 0 or pushed.stdout != new:
        print("register: trx64.toml here differs from the one in %s on GitHub, and the workflow reads the pushed one (its [registry] settings)." % repo)
        print("          Commit and push trx64.toml, then run: gh workflow run %s --repo %s" % (WORKFLOW, repo))
        print("          (or run this script again: it sees the pushed file and starts the workflow; it makes a new key then.)")
        return 0
    if gh(["workflow", "run", WORKFLOW, "--repo", repo], check=False).returncode != 0:
        gh(["workflow", "enable", WORKFLOW, "--repo", repo], check=False)
        r = gh(["workflow", "run", WORKFLOW, "--repo", repo], check=False)
        if r.returncode != 0:
            die("the registration workflow did not start (%s). Enable Actions in %s, then run: gh workflow run %s --repo %s"
                % (r.stderr.strip(), repo, WORKFLOW, repo))
    print("register: the registration workflow runs now (gh run list --repo %s); it opens the pull request at the registry. After the"
          " team merged it, every v* tag publishes by itself." % repo)
    print("register: a lost or leaked key, or a new token: run this script again.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
