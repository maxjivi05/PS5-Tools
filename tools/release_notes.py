#!/usr/bin/env python3
import os
import re
import subprocess
import sys

REPO_URL = "https://github.com/maxjivi05/PS5-Tools"
DEV_ONLY = ("tests/", ".github/", "tools/")
FIX_WORDS = re.compile(r"\b(fix|fixes|fixed|crash|crashes|hang|hangs|bug|broken|no longer)\b", re.I)
VERSION_BUMP = re.compile(r"^(PS5-Tools \d+\.\d+\.\d+|Release:|Bump version)", re.I)


def git(root, *args):
    return subprocess.run(["git", "-C", root] + list(args), check=True, capture_output=True, text=True).stdout


def version_key(tag):
    return tuple(int(x) for x in re.findall(r"\d+", tag))


def previous_tag(root, version):
    current = version_key(version)
    tags = [t for t in git(root, "tag", "--merged", "HEAD", "-l", "v*").split() if re.fullmatch(r"v\d+\.\d+\.\d+", t)]
    older = [t for t in tags if version_key(t) < current]
    return max(older, key=version_key) if older else None


def release_note_trailer(body):
    m = re.search(r"^Release-Note:\s*(\S+)\s*$", body, re.I | re.M)
    return m.group(1).lower() if m else None


def commits_since(root, tag):
    out = git(root, "log", "--no-merges", "--topo-order", "--reverse", "--format=%H%x1f%s%x1f%b%x1e", "%s..HEAD" % tag)
    for rec in out.split("\x1e"):
        rec = rec.strip("\n")
        if not rec:
            continue
        sha, subject, body = (rec.split("\x1f") + ["", ""])[:3]
        files = [f for f in git(root, "show", "--format=", "--name-only", sha).splitlines() if f]
        yield subject.strip(), body, files


def classify(subject, body, files):
    trailer = release_note_trailer(body)
    if trailer in ("skip", "fix", "new"):
        return trailer
    if VERSION_BUMP.match(subject):
        return "skip"
    if files and all(f.startswith(DEV_ONLY) or f == "VERSION" for f in files):
        return "skip"
    return "fix" if FIX_WORDS.search(subject) else "new"


def bullet(subject):
    subject = subject.rstrip(".").strip()
    return "- " + subject[:1].upper() + subject[1:]


def downloads(version):
    return "\n".join([
        "## Downloads",
        "",
        "| File | What it is |",
        "|---|---|",
        "| `PS5-Tools-Remote-%s.apk` | Android app: finds your console, installs PS5-Tools and opens it |" % version,
        "| `PS5-Tools-Remote-%s-x86_64.AppImage` | Linux app: finds your console, installs PS5-Tools and opens it |" % version,
        "| `PS5-Tools-Remote-%s-x64.msi` | Windows app: finds your console, installs PS5-Tools and opens it |" % version,
        "| `PS5-Tools-homebrew-%s.zip` | `PS5-Tools/` folder for `/data/homebrew/`, opens from websrv |" % version,
        "| `ps5-tools.elf` | Plain payload to send to the ELF loader on port 9021 |",
        "| `SHA256SUMS` | Checksums for the files above |",
        "",
        "Setup steps: [Installing PS5-Tools](%s/blob/main/docs/INSTALL.md)." % REPO_URL,
    ])


def absolute_links(text, version):
    base = "%s/blob/v%s/docs/" % (REPO_URL, version)

    def fix(m):
        target = m.group(2)
        if re.match(r"[a-z]+:", target):
            return m.group(0)
        if target.startswith("#"):
            target = "FEATURES.md" + target
        return "%s%s%s)" % (m.group(1), base, target)

    return re.sub(r"(\]\()([^)\s]+)\)", fix, text)


def first_release(root, version):
    features = absolute_links(open(os.path.join(root, "docs", "FEATURES.md")).read(), version)
    features = re.sub(r"\A# Features\s*\n", "", features).strip()
    features = re.sub(r"^## ", "### ", features, flags=re.M)
    return "\n".join([
        "First release of PS5-Tools: save backups, payload management, a file toolbox and remote access for a "
        "jailbroken PS5, with an Android companion app.",
        "",
        "## Features",
        "",
        features,
        "",
        downloads(version),
        "",
    ])


def update_release(root, version, prev):
    new, fixes = [], []
    for subject, body, files in commits_since(root, prev):
        kind = classify(subject, body, files)
        if kind == "new":
            new.append(bullet(subject))
        elif kind == "fix":
            fixes.append(bullet(subject))
    parts = []
    if new:
        parts += ["## New and improved", ""] + new + [""]
    if fixes:
        parts += ["## Fixes", ""] + fixes + [""]
    if not parts:
        parts += ["Maintenance release with no user-facing changes.", ""]
    parts += [downloads(version), "", "All changes since %s: %s/compare/%s...v%s" % (prev, REPO_URL, prev, version), ""]
    return "\n".join(parts)


def written_release(root, version, prev):
    path = os.path.join(root, "docs", "releases", version + ".md")
    if not os.path.isfile(path):
        return None
    with open(path) as f:
        parts = [f.read().strip(), "", downloads(version), ""]
    if prev:
        parts += ["All changes since %s: %s/compare/%s...v%s" % (prev, REPO_URL, prev, version), ""]
    return "\n".join(parts)


def main():
    root = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".")
    version = open(os.path.join(root, "VERSION")).read().strip()
    prev = previous_tag(root, version)
    written = written_release(root, version, prev)
    sys.stdout.write(written or (update_release(root, version, prev) if prev else first_release(root, version)))


if __name__ == "__main__":
    main()
