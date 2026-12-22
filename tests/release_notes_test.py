#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = os.path.join(ROOT, "tools", "release_notes.py")
PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        print("FAIL: " + msg)
        sys.exit(1)
    PASS += 1


def git(repo, *args):
    env = dict(os.environ, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t", GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t")
    subprocess.run(["git", "-C", repo] + list(args), check=True, capture_output=True, env=env)


def commit(repo, path, message, content="x"):
    full = os.path.join(repo, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "a") as f:
        f.write(content + "\n")
    git(repo, "add", path)
    git(repo, "commit", "-q", "-m", message)


def notes(repo):
    return subprocess.run([sys.executable, "-I", SCRIPT, repo], check=True, capture_output=True, text=True).stdout


def main():
    repo = tempfile.mkdtemp(prefix="ps5t-notes-", dir=os.path.join(ROOT, "build"))
    git(repo, "init", "-q", "-b", "main")
    commit(repo, "docs/FEATURES.md", "Initial", "# Features\n\n## Save backups\n\n- Backs up saves.\n\n## Games\n\n- Lists games. See\n"
           "[Home screen app](INSTALL.md#home-screen-app), [notes](#games) and [site](https://example.com/a).")
    commit(repo, "VERSION", "PS5-Tools 1.0.0", "1.0.0")
    out = notes(repo)
    check(out.startswith("First release of PS5-Tools"), "first release intro %r" % out[:60])
    check("## Features\n\n### Save backups\n\n- Backs up saves.\n\n### Games\n\n- Lists games. See" in out, "feature list from FEATURES.md")
    check("# Features\n" not in out.replace("## Features\n", ""), "top heading of FEATURES.md dropped")
    check("[Home screen app](https://github.com/maxjivi05/PS5-Tools/blob/v1.0.0/docs/INSTALL.md#home-screen-app)" in out,
          "relative doc links point at the release's docs")
    check("[notes](https://github.com/maxjivi05/PS5-Tools/blob/v1.0.0/docs/FEATURES.md#games)" in out, "in-page anchors point at FEATURES.md")
    check("[site](https://example.com/a)" in out, "absolute links unchanged")
    check("`PS5-Tools-Remote-1.0.0.apk`" in out and "`PS5-Tools-Remote-1.0.0-x86_64.AppImage`" in out and "`PS5-Tools-homebrew-1.0.0.zip`" in out, "downloads name the version")
    check("compare" not in out, "first release has no compare link")
    git(repo, "tag", "v1.0.0")

    commit(repo, "src/a.c", "Add a backup schedule picker")
    commit(repo, "src/b.c", "Fix crash when a save folder is empty.")
    commit(repo, "tests/t.py", "Cover the picker in tests")
    commit(repo, ".github/workflows/x.yml", "Faster CI")
    commit(repo, "src/c.c", "Internal cleanup\n\nRelease-Note: skip")
    commit(repo, "src/d.c", "Autoload list keeps its order when a payload is switched back on\n\nRelease-Note: fix")
    commit(repo, "src/e.c", "pages load faster on the console")
    git(repo, "switch", "-q", "-c", "feature/x")
    commit(repo, "src/f.c", "Add USB backup target")
    git(repo, "switch", "-q", "main")
    git(repo, "merge", "-q", "--no-ff", "-m", "Merge pull request #7 from feature/x", "feature/x")
    with open(os.path.join(repo, "VERSION"), "w") as f:
        f.write("1.0.1\n")
    git(repo, "commit", "-q", "-am", "PS5-Tools 1.0.1")
    out = notes(repo)
    new = out.split("## New and improved\n\n", 1)[1].split("\n\n", 1)[0].splitlines()
    fixes = out.split("## Fixes\n\n", 1)[1].split("\n\n", 1)[0].splitlines()
    check(sorted(new) == ["- Add USB backup target", "- Add a backup schedule picker", "- Pages load faster on the console"],
          "new and improved list %s" % new)
    check(sorted(fixes) == ["- Autoload list keeps its order when a payload is switched back on", "- Fix crash when a save folder is empty"],
          "fixes list %s" % fixes)
    check("Merge pull request" not in out and "Cover the picker" not in out and "Faster CI" not in out, "merge, test and CI commits skipped")
    check("Internal cleanup" not in out and "PS5-Tools 1.0.1" not in out, "trailer skip and version bump skipped")
    check(out.rstrip().endswith("https://github.com/maxjivi05/PS5-Tools/compare/v1.0.0...v1.0.1"), "compare link to the previous release")
    git(repo, "tag", "v1.0.1")
    check(notes(repo) == out, "re-running on the tagged release gives the same notes")

    commit(repo, "tests/u.py", "More tests")
    with open(os.path.join(repo, "VERSION"), "w") as f:
        f.write("1.0.2\n")
    git(repo, "commit", "-q", "-am", "PS5-Tools 1.0.2")
    out = notes(repo)
    check(out.startswith("Maintenance release with no user-facing changes."), "empty release says so %r" % out[:60])
    check("v1.0.1...v1.0.2" in out, "compares against the newest older release")

    commit(repo, "docs/releases/1.0.2.md", "Notes for 1.0.2", "Written by hand.\n\n## Highlights\n\n- One thing.")
    out = notes(repo)
    check(out.startswith("Written by hand.\n\n## Highlights\n\n- One thing.\n\n## Downloads\n"), "written notes come first %r" % out[:80])
    check("`PS5-Tools-Remote-1.0.2.apk`" in out and "v1.0.1...v1.0.2" in out and "More tests" not in out, "downloads and compare link follow")
    print("release notes: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
