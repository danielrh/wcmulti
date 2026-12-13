#!/usr/bin/env python3
"""The site's visitor counter (GoatCounter, site hellcatv) hooked into pages: the user, 2026-12-13, "in all the
fireflyk64.github.io/ webpages please hook in goatcounter ... the javascript must be mirrored locally so we couldn't get
owned if a malicious user takes over goatcounter.com ... the src should actually be at fireflyk64.github.io/count.js
toplevel".  The tag names our own copy of count.js at the site's top (web/count.js here, byte for byte gc.zgo.at's,
ISC licence), never theirs; only the count itself goes to hellcatv.goatcounter.com.

  scripts/goatcounter.py FILE.html ...      add the tag to each page that lacks it (before </head>, else at the end)
  scripts/goatcounter.py --site PAGES_DIR   every page of a Pages clone, and count.js at its top
  scripts/goatcounter.py --staged PAGES_DIR the clone's staged pages only, staged again (its pre-commit hook: a deploy
                                            from a source without the tag still publishes it)

A page that only sends the browser on (a refresh or location.replace of a few lines) is left alone: the page it lands
on counts the visit.  count.js itself counts nothing on localhost or inside a frame.
"""
import os, re, shutil, subprocess, sys

TAG = '<script data-goatcounter="https://hellcatv.goatcounter.com/count" async src="/count.js"></script>'
COUNT_JS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "web", "count.js")


def hook(path):
    """True when the page was changed."""
    with open(path, encoding="utf-8", errors="surrogateescape") as f:
        s = f.read()
    if "data-goatcounter" in s:
        return False
    if len(s) < 1024 and re.search(r'http-equiv="refresh"|location\.replace', s):
        return False
    m = re.search(r"</head>", s, re.I)
    if m:
        s = s[:m.start()] + TAG + "\n" + s[m.start():]
    else:
        s = s + ("" if s.endswith("\n") else "\n") + TAG + "\n"
    with open(path, "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(s)
    return True


def main(argv):
    if len(argv) == 2 and argv[0] in ("--site", "--staged"):
        site = argv[1]
        if argv[0] == "--site":
            pages = [os.path.join(d, n) for d, dirs, names in os.walk(site) if ".git" not in d.split(os.sep)
                     for n in names if n.endswith(".html")]
            shutil.copyfile(COUNT_JS, os.path.join(site, "count.js"))
        else:
            out = subprocess.run(["git", "-C", site, "diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z"],
                                 check=True, capture_output=True).stdout.decode()
            pages = [os.path.join(site, n) for n in out.split("\0") if n.endswith(".html")]
        changed = [p for p in sorted(pages) if os.path.isfile(p) and hook(p)]
        if argv[0] == "--staged" and changed:
            subprocess.run(["git", "-C", site, "add", "--"] + [os.path.relpath(p, site) for p in changed], check=True)
    else:
        changed = [p for p in argv if hook(p)]
    for p in changed:
        print("goatcounter: hooked into", p)


if __name__ == "__main__":
    main(sys.argv[1:])
