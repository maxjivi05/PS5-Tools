#!/usr/bin/env python3
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREFIX = "upstream/"


def git(args, cwd=ROOT, check=True):
    r = subprocess.run(["git"] + args, cwd=cwd, capture_output=True, text=True)
    if check and r.returncode != 0:
        raise SystemExit("git %s failed in %s: %s" % (" ".join(args), cwd, r.stderr.strip()))
    return r.stdout.strip()


def modules():
    out = git(["config", "-f", ".gitmodules", "--get-regexp", r"^submodule\..*\.path$"])
    paths = [line.split(" ", 1)[1] for line in out.splitlines()]
    return sorted(p for p in paths if p.startswith(PREFIX))


def pinned(path):
    return git(["ls-files", "-s", path]).split()[1]


def url_of(path):
    return git(["config", "-f", ".gitmodules", "submodule.%s.url" % path])


def remote(path):
    head = ""
    tags = {}
    for line in git(["ls-remote", url_of(path), "HEAD", "refs/tags/*"]).splitlines():
        sha, ref = line.split("\t")
        if ref == "HEAD":
            head = sha
        elif ref.endswith("^{}"):
            tags[ref[10:-3]] = sha
        else:
            tags.setdefault(ref[10:], sha)
    return head, tags


def latest_release(path):
    slug = url_of(path).split("github.com/")[-1].removesuffix(".git")
    r = subprocess.run(["gh", "api", "repos/%s/releases/latest" % slug, "--jq", ".tag_name"], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def target(path):
    pin = pinned(path)
    head, tags = remote(path)
    names = {sha: name for name, sha in tags.items()}
    if pin in names:
        newest = latest_release(path)
        if newest in tags:
            return pin, names[pin], tags[newest], newest
        return pin, names[pin], pin, names[pin]
    return pin, pin[:10], head, "HEAD " + head[:10]


def status(names):
    stale = 0
    for path in names:
        pin, shown, want, label = target(path)
        mark = "ok     " if pin == want else "behind "
        stale += pin != want
        print("%s%-34s %-22s %s" % (mark, path, shown, "" if pin == want else "-> " + label))
    return stale


def update(names):
    changed = []
    for path in names:
        pin, shown, want, label = target(path)
        if pin == want:
            continue
        full = os.path.join(ROOT, path)
        if not os.path.exists(os.path.join(full, ".git")):
            git(["submodule", "update", "--init", path])
        shallow = git(["rev-parse", "--is-shallow-repository"], cwd=full) == "true"
        git(["fetch", "--quiet"] + (["--depth", "1"] if shallow else []) + ["origin", want], cwd=full)
        git(["checkout", "--quiet", "--detach", want], cwd=full)
        git(["add", path])
        changed.append("%s %s -> %s" % (path, shown, label))
    print("\n".join(changed) if changed else "all reference sources are current")
    if changed:
        print("staged; review with `git diff --cached --submodule=log` and commit")


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "status"
    known = modules()
    names = [PREFIX + n if not n.startswith(PREFIX) else n for n in sys.argv[2:]] or known
    bad = [n for n in names if n not in known]
    if bad or cmd not in ("status", "update"):
        raise SystemExit("usage: upstream.py [status|update] [name ...]\nknown: " + " ".join(k[len(PREFIX):] for k in known))
    if cmd == "status":
        status(names)
    else:
        update(names)


if __name__ == "__main__":
    main()
