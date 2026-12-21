#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The registration of a maintainer (tools/registry_register.py, tools/register.py's trx64.toml edit); no network, no secret.

    python3 -I tests/tools/test_registry_register.py

  R1  a table is added after the comments and the other tables, which stay byte for byte
  R2  a login that is there is refused (case does not count); the same key is "unchanged", another one replaces the key line
  R3  a bad login or key is refused
  R4  the table holds login and key only: no core id is registered (registry T239.4.1 D6)
  R5  with a fake GitHub: fork made, branch register-<login> written, the pull request opened once; a re-run keeps it, rewrites the branch
  R6  a login already registered with the same values opens nothing
  R8  a header with a trailing comment counts, in maintainers.toml and in trx64.toml
  R9  the token's scopes: public_repo or repo, with workflow, pass; others, none, or no workflow do not
  R7  trx64.toml: publish and maintainer are set, comments stay, a missing key or section is added
  R10 the registry's old name in a seed trx64.toml reads as trx64-mc/registry
  R11 the text register.py and new_core.py write: the old name becomes trx64-mc/registry, the seed's stale note says what turns publish on
      (gone once it is on), the rest stays
"""
import base64
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import registry_register as rr  # noqa: E402
import register  # noqa: E402
import trx64cfg  # noqa: E402

fails = 0
KEY = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKECtLlIJDGgBZOhGQPZQ8y1x trx64-registry-bob"
KEY2 = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIJnF8o3Yg3p9yq3z1Kq0r6k0l1x2c3v4b5n6m7a8s9d0 trx64-registry-bob"
HEAD = """# Way 2: one table per person.
# [[maintainer]]
# login = "github-login"
"""


def check(ok, what):
    global fails
    print("%s %s" % ("ok  " if ok else "FAIL", what))
    if not ok:
        fails += 1


def refused(fn, *a):
    try:
        fn(*a)
    except rr.Error:
        return True
    return False


class Fake:
    """The few GitHub calls of the registration: the registry and its fork, as dicts."""
    def __init__(self, text, fork=False, prs=None):
        self.maint, self.fork_made, self.prs, self.calls = text, fork, prs if prs is not None else [], []
        self.branch = {}
        self.sha = {"head": "h1"}

    def call(self, method, path, body=None, **kw):
        self.calls.append((method, path.split("?")[0]))
        if path == "user":
            return {"login": "Bob"}
        if path == "repos/trx64-mc/registry":
            return {"default_branch": "main"}
        if path == "repos/Bob/registry":
            return {"x": 1} if self.fork_made else None
        if path == "repos/trx64-mc/registry/forks":
            self.fork_made = True
            return {}
        if path == "repos/Bob/registry/git/ref/heads/main":
            return {"object": {"sha": "h1"}}
        if path.endswith("/merge-upstream"):
            return {}
        if path == "repos/trx64-mc/registry/git/ref/heads/main":
            return {"object": {"sha": "h1"}}
        if path.startswith("repos/Bob/registry/git/ref/heads/register-") and method == "GET":
            return {"object": {"sha": "old"}} if "reg" in self.branch else None
        if path.startswith("repos/Bob/registry/git/refs"):
            self.branch["reg"] = body.get("sha")
            return {}
        if path.startswith("repos/Bob/registry/contents/maintainers.toml") and method == "GET":
            assert path.endswith("?ref=register-Bob"), path
            return {"content": base64.b64encode(self.maint.encode()).decode(), "sha": "s1"}
        if path.startswith("repos/Bob/registry/contents/maintainers.toml"):
            self.branch["text"] = base64.b64decode(body["content"]).decode()
            self.branch["put"] = body
            return {}
        if path.startswith("repos/trx64-mc/registry/pulls") and method == "GET":
            return list(self.prs)
        if path == "repos/trx64-mc/registry/pulls" and method == "POST":
            self.branch["pr"] = body
            self.prs.append({"html_url": "https://example.test/pr/1"})
            return {"html_url": "https://example.test/pr/1"}
        raise AssertionError("unexpected %s %s" % (method, path))


# R1
t = rr.add_maintainer(HEAD, "bob", KEY)
check(t.startswith(HEAD) and t.endswith('[[maintainer]]\nlogin = "bob"\nkey = "%s"\n' % KEY), "R1 table appended, comments kept")
t2 = rr.add_maintainer(t, "carol", KEY2)
check(t2.startswith(t) and rr.find(t2, "carol") == KEY2 and rr.find(t2, "bob") == KEY, "R1 second table, first untouched")
check(rr.find(HEAD, "github-login") is None, "R1 a commented table is no maintainer")
check(rr.add_maintainer("", "bob", KEY).startswith("[[maintainer]]"), "R1 empty file")
# R2
check(refused(rr.add_maintainer, t, "BOB", KEY), "R2 duplicate login refused, case-insensitive")
check(rr.register(t, "bob", KEY) == (t, "unchanged"), "R2 same key: unchanged")
u, how = rr.register(t2, "bob", KEY2)
check(how == "updated" and rr.find(u, "bob") == KEY2 and rr.find(u, "carol") == KEY2
      and u.startswith(HEAD) and u.endswith(t2[t2.index("[[maintainer]]\nlogin = \"carol\""):]), "R2 update changes only bob's key line")
check(rr.register(HEAD, "bob", KEY)[1] == "added", "R2 register adds")
# R3
check(refused(rr.add_maintainer, HEAD, "-bad", KEY), "R3 bad login")
check(refused(rr.add_maintainer, HEAD, "bob", "-----BEGIN OPENSSH PRIVATE KEY-----"), "R3 not a public key")
check(refused(rr.add_maintainer, HEAD, "bob", KEY + "\nkey = 1"), "R3 key on one line")
# R4
check("cores" not in rr.add_maintainer(HEAD, "bob", KEY)[len(HEAD):], "R4 no core id in the table")
cfg = trx64cfg.load(strict=True)[0]
check(cfg["registry"]["repository"] == "trx64-mc/registry", "R10 the registry repository is trx64-mc/registry (this trx64.toml: %r)"
      % trx64cfg.toml_load(trx64cfg.path()).get("registry", {}).get("repository"))
# R5
f = Fake(HEAD)
url, what = rr.run(f, "trx64-mc/registry", KEY, "Bob/my-core")
check(url == "https://example.test/pr/1" and "opened" in what, "R5 pull request opened")
check(("POST", "repos/trx64-mc/registry/forks") in f.calls and f.branch["text"] == rr.add_maintainer(HEAD, "Bob", KEY), "R5 fork made, branch holds the new table, login is the token's")
check(f.branch["put"]["branch"] == "register-Bob" and f.branch["pr"]["head"] == "Bob:register-Bob" and f.branch["pr"]["base"] == "main", "R5 branch register-<login>, head and base")
check("waits for the registry's team" in f.branch["pr"]["body"] and KEY in f.branch["pr"]["body"] and f.branch["pr"]["title"] == "Register Bob", "R5 title and text name the login, team and key")
n = len([c for c in f.calls if c == ("POST", "repos/trx64-mc/registry/pulls")])
url, what = rr.run(f, "trx64-mc/registry", KEY2, "Bob/my-core")
check(len([c for c in f.calls if c == ("POST", "repos/trx64-mc/registry/pulls")]) == n and "kept" in what and url == "https://example.test/pr/1", "R5 re-run reuses the open pull request")
check(rr.find(f.branch["text"], "Bob") == KEY2 and ("PATCH", "repos/Bob/registry/git/refs/heads/register-Bob") in f.calls, "R5 re-run rewrites the branch")
# R6
f = Fake(rr.add_maintainer(HEAD, "bob", KEY))
url, what = rr.run(f, "trx64-mc/registry", KEY, "Bob/my-core")
check("nothing to do" in what and "pr" not in f.branch and "put" not in f.branch, "R6 already registered: nothing pushed, no pull request")
# R7
toml = '[fork]\ncores = ["x1"]\n\n[registry]\n# note\npublish = false\nrepository = "trx64-mc/registry"\nmaintainer = ""\nstate = "experimental"\n'
n7 = register.set_registry_keys(toml, "bob")
check('publish = true\n' in n7 and 'maintainer = "bob"\n' in n7 and "# note\n" in n7 and 'state = "experimental"\n' in n7 and n7.count("[registry]") == 1, "R7 values set, comment kept")
n7 = register.set_registry_keys('[registry]\nstate = "maintained"\n[next]\na = 1\n', "bob")
check(n7 == '[registry]\npublish = true\nmaintainer = "bob"\nstate = "maintained"\n[next]\na = 1\n', "R7 missing keys added inside the table")
check(register.set_registry_keys("[fork]\n", "bob").endswith('[registry]\npublish = true\nmaintainer = "bob"\n'), "R7 missing section added")
check(trx64cfg.toml_loads(register.set_registry_keys(toml, "bob"))["registry"]["publish"] is True, "R7 result parses")
check(register.token_url("o/r").startswith("https://github.com/settings/tokens/new?scopes=public_repo%2Cworkflow&description="), "R7 token page asks the scopes public_repo and workflow")

# R8
c = rr.add_maintainer('[[maintainer]]   # bob\nlogin = "bob"\nkey = "%s"\n' % KEY, "carol", KEY2)
check(rr.find(c, "bob") == KEY and rr.find(c, "carol") and refused(rr.add_maintainer, c, "bob", KEY), "R8 [[maintainer]] # comment is a table")
check(rr.replace_maintainer(c, "bob", KEY2).startswith('[[maintainer]]   # bob\nlogin = "bob"\nkey = "%s"\n' % KEY2), "R8 and is replaced")
n8 = register.set_registry_keys('[registry] # the registry\nstate = "maintained"\n', "bob")
check(n8 == '[registry] # the registry\npublish = true\nmaintainer = "bob"\nstate = "maintained"\n', "R8 [registry] # comment is the table")
# R9
check(register.scopes_ok("public_repo, workflow") and register.scopes_ok("gist, repo, workflow") and register.scopes_ok("read:org,public_repo,workflow"), "R9 public_repo or repo, with workflow, pass")
check(not register.scopes_ok("") and not register.scopes_ok(None) and not register.scopes_ok("gist, read:org, workflow") and not register.scopes_ok("repo_deployment"), "R9 other scopes fail")
check(not register.scopes_ok("public_repo") and not register.scopes_ok("repo"), "R9 without workflow fails (registry #26 item 12)")
# R11: the seed's [registry] block as every fork got it (ci/upstream.toml frozen trx64.toml), not this repository's trx64.toml, which a fork rewrites
seed = ('[fork]\ncores = ["x1"]\n\n[registry]\n# T239.4.5: the release workflow writes the core\'s registry entry and opens the pull request.'
        + trx64cfg.STALE_REGISTRY_NOTE + '\npublish = false\nrepository = "Jondalar/TRX64U-MC-CoreRegistry"\nmaintainer = ""\nstate = "experimental"\n')
off = trx64cfg.registry_current(seed)
check(off == seed.replace("Jondalar/TRX64U-MC-CoreRegistry", "trx64-mc/registry").replace(trx64cfg.STALE_REGISTRY_NOTE, trx64cfg.REGISTRY_NOTE_OFF),
      "R11 new_core: the old name becomes trx64-mc/registry, the stale note says what turns publish on, every other byte stays")
on = trx64cfg.registry_current(register.set_registry_keys(seed, "bob"))
check('repository = "trx64-mc/registry"\n' in on and "TRX64U-MC-CoreRegistry" not in on and "Off until" not in on and 'publish = true\n' in on,
      "R11 register: publish on, the name current, no note")
check(trx64cfg.registry_current(off) == off and trx64cfg.registry_current(on) == on and trx64cfg.toml_loads(on)["registry"]["repository"] == "trx64-mc/registry",
      "R11 a second pass changes nothing, the text parses")
check(trx64cfg.registry_current(register.set_registry_keys(off, "bob")) == on, "R11 register after new_core gives the same text")
check(trx64cfg.registry_current('[registry]\nrepository = "someone/else"\n') == '[registry]\nrepository = "someone/else"\n', "R11 another registry stays")
print("%d failed" % fails if fails else "all passed")
sys.exit(1 if fails else 0)
