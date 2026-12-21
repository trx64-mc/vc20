#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The registration of a maintainer at the registry (MultiCore T239.4.5 D12): a pull request that adds his login and public key to the
registry's maintainers.toml, so that the entries his `v*` tags sign (the registry's workflow publish-entry.yml, called from the pipeline) merge by themselves (way 2). The registry's team
reviews and merges it: maintainers.toml is a code-owned file. It is made once per account: no core id is registered (registry T239.4.1 D6),
the first signed entry of a free id takes it.

    python3 tools/registry_register.py          (the workflow .github/workflows/registry-register.yml runs it; tools/register.py starts it)

Environment: REGISTRY_TOKEN (a classic token of the maintainer, scopes public_repo and workflow), REGISTRY_SSH_PUB (his public signing key).
The login is the token's. The registry is trx64.toml [registry] repository. The branch is register-<login> in the maintainer's fork of the registry; an open pull request of that
branch is kept and only its branch is rewritten.

The TOML editing is text editing: comments and the tables of the other maintainers stay byte for byte.
"""
import base64
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "ci"))
import ghrel  # noqa: E402
import trx64cfg  # noqa: E402

LOGIN_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9-]{0,38}")
KEY_RE = re.compile(r"(ssh-ed25519|ssh-rsa|ecdsa-sha2-nistp(?:256|384|521)|sk-ssh-ed25519@openssh\.com) [A-Za-z0-9+/=]+(?: [^\r\n]*)?")
MAINTAINERS = "maintainers.toml"

_HEADER = re.compile(r"^\s*\[")
_MAINTAINER_HEADER = re.compile(r"^\s*\[\[maintainer\]\]\s*(#.*)?$")
_LOGIN = re.compile(r'^\s*login\s*=\s*"([^"]*)"\s*(#.*)?$')


class Error(Exception):
    pass


def _check(login, key):
    if not LOGIN_RE.fullmatch(login or ""):
        raise Error("%r is not a GitHub login" % login)
    if "\n" in (key or "") or not KEY_RE.fullmatch((key or "").strip()):
        raise Error("the key is not a public SSH key on one line")


def _table(login, key):
    return '[[maintainer]]\nlogin = "%s"\nkey = "%s"\n' % (login, key.strip())


def _blocks(text):
    """[(login or None, first line, line after the last)] of every [[maintainer]] table; comment lines hold no login."""
    lines = text.splitlines(keepends=True)
    out, start = [], None
    for n, ln in enumerate(lines + ["[end]\n"]):
        if _HEADER.match(ln):
            if start is not None:
                login = None
                for m in lines[start:n]:
                    g = _LOGIN.match(m)
                    if g:
                        login = g.group(1)
                out.append((login, start, n))
            start = n if _MAINTAINER_HEADER.match(ln) else None
    return out, lines


def find(text, login):
    """The key of a maintainer's table ("" when it has none), or None. Case does not count in a login."""
    blocks, lines = _blocks(text)
    for lg, a, b in blocks:
        if lg and lg.lower() == login.lower():
            k = re.search(r'(?m)^key\s*=\s*"([^"]*)"', "".join(lines[a:b]))
            return k.group(1) if k else ""
    return None


def add_maintainer(text, login, key):
    """The text with a new [[maintainer]] table appended after everything else. A login that is there already is an Error."""
    _check(login, key)
    if find(text, login) is not None:
        raise Error("%s is in %s already" % (login, MAINTAINERS))
    if text and not text.endswith("\n"):
        text += "\n"
    return text + ("\n" if text.strip() else "") + _table(login, key)


def replace_maintainer(text, login, key):
    """The text with the key line of that login's table replaced (a renewed key); every other line stays."""
    _check(login, key)
    blocks, lines = _blocks(text)
    for lg, a, b in blocks:
        if lg and lg.lower() == login.lower():
            new = 'key = "%s"\n' % key.strip()
            for n in range(a, b):
                if re.match(r"^key\s*=", lines[n]):
                    lines[n], new = new, None
                    break
            if new:
                lines.insert(b, new)
            return "".join(lines)
    raise Error("%s is not in %s" % (login, MAINTAINERS))


def register(text, login, key):
    """(new text, "added" | "updated" | "unchanged")."""
    have = find(text, login)
    if have is None:
        return add_maintainer(text, login, key), "added"
    if have.strip() == key.strip():
        return text, "unchanged"
    return replace_maintainer(text, login, key), "updated"


def fork_ready(api, reg):
    """The maintainer's fork of the registry `reg` (made when missing, its default branch brought up to the registry's):
    (login of the token, default branch, the registry's head sha, the fork's name)."""
    me = api.call("GET", "user")["login"]
    base = api.call("GET", "repos/%s" % reg)["default_branch"]
    fork = "%s/%s" % (me, reg.split("/")[1])
    if not api.call("GET", "repos/%s" % fork):
        api.call("POST", "repos/%s/forks" % reg, {"default_branch_only": True})
        for _ in range(30):
            if api.call("GET", "repos/%s/git/ref/heads/%s" % (fork, base)):
                break
            time.sleep(5)
    api.call("POST", "repos/%s/merge-upstream" % fork, {"branch": base})
    head = api.call("GET", "repos/%s/git/ref/heads/%s" % (reg, base))["object"]["sha"]
    return me, base, head, fork


def reset_branch(api, fork, branch, head):
    """The branch of the fork at `head` (made, or moved there)."""
    if api.call("GET", "repos/%s/git/ref/heads/%s" % (fork, branch)):
        api.call("PATCH", "repos/%s/git/refs/heads/%s" % (fork, branch), {"sha": head, "force": True})
    else:
        api.call("POST", "repos/%s/git/refs" % fork, {"ref": "refs/heads/" + branch, "sha": head})


def body(login, key, how, repo):
    return ("Registration of `%s` as a maintainer, opened by the registration workflow of `%s`.\n\n"
            "- key: `%s`\n- %s\n\n"
            "`maintainers.toml` is a code-owned file: this pull request waits for the registry's team. After its merge the signed entries of a `v*` tag "
            "from this account merge by themselves (way 2) for every core id that is free or this account's; before it, every entry waits for the team (way 1).\n" % (
                login, repo, key, how))


def open_pull_request(api, reg, me, branch):
    """The open pull request of the maintainer's branch against the registry, or None."""
    items = api.call("GET", "repos/%s/pulls?state=open&head=%s:%s" % (reg, me, branch)) or []
    return items[0] if items else None


def run(api, reg, key, repo):
    """Registration of the token's account at `reg`. Returns (url of the pull request or None, what was done)."""
    me, base, head, fork = fork_ready(api, reg)
    branch = "register-" + me
    old = open_pull_request(api, reg, me, branch)
    reset_branch(api, fork, branch, head)
    cur = api.call("GET", "repos/%s/contents/%s?ref=%s" % (fork, MAINTAINERS, branch))
    text = base64.b64decode(cur["content"]).decode("utf-8") if cur else ""
    new, action = register(text, me, key)
    if action == "unchanged":
        return (old or {}).get("html_url"), "%s is in %s with this key already: nothing to do" % (me, MAINTAINERS)
    put = {"message": "%s: %s %s" % (MAINTAINERS, action, me), "branch": branch, "content": base64.b64encode(new.encode()).decode()}
    if cur:
        put["sha"] = cur["sha"]
    api.call("PUT", "repos/%s/contents/%s" % (fork, MAINTAINERS), put)
    how = "a new table" if action == "added" else "the key of the table that is there"
    if old:
        return old.get("html_url"), "the open pull request of %s is kept; its branch holds the new text" % branch
    pr = api.call("POST", "repos/%s/pulls" % reg, {"title": "Register %s" % me, "head": "%s:%s" % (me, branch),
                                                   "base": base, "body": body(me, key, how, repo)})
    return pr.get("html_url"), "pull request opened (%s)" % action


def main(argv):
    if argv:
        raise SystemExit(__doc__)
    token, key = os.environ.get("REGISTRY_TOKEN", ""), os.environ.get("REGISTRY_SSH_PUB", "").strip()
    if not token or not key:
        raise SystemExit("registry_register: REGISTRY_TOKEN and REGISTRY_SSH_PUB are wanted (run tools/register.py; docs/upstream/registry.md)")
    try:
        reg = trx64cfg.load(strict=True)[0]["registry"]["repository"]
        url, what = run(ghrel.Api(reg, token=token), reg, key, os.environ.get("GITHUB_REPOSITORY", "this repository"))
    except (Error, ghrel.Error) as e:
        raise SystemExit("registry_register: %s" % e)
    print("registry_register: %s%s" % (what, ": " + url if url else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
