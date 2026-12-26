#!/usr/bin/env python3
import datetime
import json
import os
import re
import subprocess
import sys

FETCH = r"(?:irm|iwr|invoke-restmethod|invoke-webrequest|curl(?:\.exe)?|wget)"
RUN = r"(?:iex|invoke-expression)"
RULES = [re.compile(rule, re.I | re.S) for rule in (
    r"\b%s\b[\s(&{\"'$]*%s\b\s+(?!\.\.\.|…)\S" % (RUN, FETCH),
    r"\b%s\b\s+(?!\.\.\.|…)[^\n|]+\|\s*%s\b" % (FETCH, RUN),
    r"\b%s\b[^\n]{0,80}\bdownloadstring\s*\(" % RUN,
    r"\bdownloadstring\s*\([^\n]*\|\s*%s\b" % RUN,
    r"\bmshta(?:\.exe)?\s+[\"']?https?:",
    r"\bpowershell(?:\.exe)?\b[^\n]{0,80}\s-e(?:nc|ncodedcommand|c)?\s+[\"']?[a-z0-9+/=]{40,}",
)]
TRUSTED = {"OWNER", "MEMBER", "COLLABORATOR"}


def is_scam(comment):
    return comment["author_association"] not in TRUSTED and any(rule.search(comment["body"] or "") for rule in RULES)


def api(*args):
    return subprocess.run(["gh", "api", *args], check=True, capture_output=True, text=True).stdout


def main():
    repo, days, dry = os.environ["GITHUB_REPOSITORY"], int(os.environ.get("DAYS") or 2), os.environ.get("DRY_RUN") == "true"
    since = (datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(days=days)).strftime("%Y-%m-%dT%H:%M:%SZ")
    seen = [json.loads(line) for line in api("--paginate", "repos/%s/issues/comments?per_page=100&since=%s" % (repo, since), "--jq", ".[] | tojson").splitlines()]
    bad = [c for c in seen if is_scam(c)]
    for comment in bad:
        print("%s %s by %s on issue %s" % ("would delete" if dry else "deleting", comment["id"], comment["user"]["login"], comment["issue_url"].rsplit("/", 1)[1]))
        print("\n".join("    " + line for line in comment["body"].splitlines()), flush=True)
        if not dry:
            api("-X", "DELETE", "repos/%s/issues/comments/%d" % (repo, comment["id"]))
    print("scam replies: %d comments checked, %d %s" % (len(seen), len(bad), "found" if dry else "deleted"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
