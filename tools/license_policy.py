#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 N2UGS
"""The license policy of the N2UGS fork (docs/CLEANROOM.md, "License policy of this fork"), run by
tools/license_grep.sh.

The fork is GPL-3.0-or-later as a whole. Every file it builds or ships may carry its own notice, as long as that
license can be combined into a GPL-3.0-or-later work: the upstream RadioFoundry files keep their MIT notices, the
fork's own files are GPL-3.0-or-later, vendored libraries keep theirs. So every tracked source file outside
third_party/, codecs/ and LICENSES/ must have a license:

- an SPDX-License-Identifier line in its first 30 lines, or a REUSE.toml annotation whose path covers it;
- every license id in that expression is in ALLOWED (licenses that combine into GPL-3.0-or-later, and OFL-1.1 for
  the font data only);
- every license id used has its text in LICENSES/<id>.txt.

    tools/license_policy.py               the tree (Python 3.11 or later: REUSE.toml is TOML)
    tools/license_policy.py --self-test
Exit status 0 when every file complies, 1 otherwise.
"""
import fnmatch
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Licenses a file may carry in a GPL-3.0-or-later work: GPL-3.0-or-later itself, the LGPL (its code may be conveyed
# under the GPL), and permissive licenses compatible with GPLv3
ALLOWED = {"GPL-3.0-or-later", "LGPL-2.1-only", "LGPL-2.1-or-later", "LGPL-3.0-or-later", "MIT", "BSD-2-Clause",
           "BSD-3-Clause", "ISC", "Apache-2.0", "Zlib", "CC0-1.0"}
# Licenses for data, not code, with the files that may carry them: a font's glyphs (OFL-1.1 lets a font be bundled
# with any program; the program's license doesn't extend to it)
DATA_ONLY = {"OFL-1.1": ("core/ui/cjk_font_data.c",)}
SKIP = ("third_party/", "codecs/", "LICENSES/")
SOURCE = re.compile(r"(\.(c|h|S|s|py|js|mjs|cjs|sh|mk|ld|css|html|toml|yml|yaml)|(^|/)Makefile)$")
SPDX = re.compile(r"SPDX-License-Identifier:\s*(.+)")
OPERATORS = {"AND", "OR", "WITH"}


def tracked(root):
    out = subprocess.run(["git", "-C", root, "ls-files"], capture_output=True, text=True, check=True).stdout
    return [p for p in out.split("\n") if p]


def ids(expr):
    """The license ids of an SPDX expression: an id, then operator and id pairs (parentheses skipped); it ends at
    anything else (a comment's end, prose after it)"""
    toks = re.findall(r"[A-Za-z0-9.+-]+|\S", expr)
    out, want_id = [], True
    for t in toks:
        if t in "()":
            continue
        if want_id and re.fullmatch(r"[A-Za-z0-9.+-]+", t) and t not in OPERATORS:
            out.append(t)
            want_id = False
        elif not want_id and t in OPERATORS:
            want_id = True
        else:
            break
    return out


def file_ids(root, path):
    """The license ids a file's own SPDX line names, or None when it has none"""
    try:
        with open(os.path.join(root, path), encoding="utf-8", errors="replace") as f:
            head = [next(f, "") for _ in range(30)]
    except OSError:
        return None
    for line in head:
        m = SPDX.search(line)
        if m:
            # the expression ends at the line's end; a block comment may go on with prose after it
            return ids(m.group(1))
    return None


def reuse_annotations(root):
    """[(globs, [ids])] from REUSE.toml"""
    path = os.path.join(root, "REUSE.toml")
    if not os.path.isfile(path):
        return []
    import tomllib
    with open(path, "rb") as f:
        data = tomllib.load(f)
    out = []
    for a in data.get("annotations", []):
        paths = a.get("path", [])
        out.append(([paths] if isinstance(paths, str) else list(paths), ids(a.get("SPDX-License-Identifier", ""))))
    return out


def reuse_match(glob, path):
    """REUSE's path rule: * stays inside a directory, ** crosses them"""
    rx = re.escape(glob).replace(r"\*\*", "\0").replace(r"\*", "[^/]*").replace("\0", ".*")
    return re.fullmatch(rx, path) is not None


def check(root):
    problems = []
    notes = reuse_annotations(root)
    used = set()
    count = 0
    for path in tracked(root):
        if path.startswith(SKIP) or not SOURCE.search(path):
            continue
        count += 1
        found = file_ids(root, path)
        if found is None:
            for globs, lic in notes:
                if any(reuse_match(g, path) for g in globs):
                    found = lic
                    break
        if not found:
            problems.append("%s: no license (an SPDX-License-Identifier line, or a REUSE.toml annotation)" % path)
            continue
        for lic in found:
            used.add(lic)
            if lic in DATA_ONLY:
                if not any(fnmatch.fnmatchcase(path, g) for g in DATA_ONLY[lic]):
                    problems.append("%s: %s is for font data only (%s)" % (path, lic, ", ".join(DATA_ONLY[lic])))
            elif lic not in ALLOWED:
                problems.append("%s: %s can't be combined into the fork's GPL-3.0-or-later (allowed: %s)"
                                % (path, lic, ", ".join(sorted(ALLOWED))))
    for globs, lic in notes:
        used.update(lic)
    for lic in sorted(used):
        if not os.path.isfile(os.path.join(root, "LICENSES", lic + ".txt")):
            problems.append("LICENSES/%s.txt: missing (a file carries %s)" % (lic, lic))
    return problems, count


def self_test():
    import shutil
    import tempfile
    fails = []

    def ok(cond, what):
        print("%s %s" % ("ok  " if cond else "FAIL", what))
        if not cond:
            fails.append(what)

    ok(ids("MIT AND (ISC OR GPL-3.0-or-later)") == ["MIT", "ISC", "GPL-3.0-or-later"], "ids: operators dropped")
    ok(ids("MIT */") == ["MIT"] and ids("MIT Copyright (c) 2026 Someone") == ["MIT"], "ids: what follows the expression dropped")
    ok(reuse_match("docs/**", "docs/a/b.md") and not reuse_match("*.md", "docs/a.md") and reuse_match("*.md", "a.md"),
       "REUSE.toml paths: * in a directory, ** across")
    tmp = tempfile.mkdtemp()
    try:
        def put(path, text):
            full = os.path.join(tmp, path)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "w", encoding="utf-8") as f:
                f.write(text)
        subprocess.run(["git", "init", "-q", tmp], check=True)
        put("LICENSES/MIT.txt", "x")
        put("LICENSES/GPL-3.0-or-later.txt", "x")
        put("a.c", "// SPDX-License-Identifier: MIT\n")
        put("b.c", "// SPDX-License-Identifier: GPL-3.0-or-later\n")
        put("vendor/c.c", "/* no notice */\n")
        put("REUSE.toml", 'version = 1\n[[annotations]]\npath = ["vendor/**", "REUSE.toml"]\nSPDX-License-Identifier = "MIT"\n')
        subprocess.run(["git", "-C", tmp, "add", "-A"], check=True)
        p, n = check(tmp)
        ok(p == [] and n == 4, "MIT, GPL-3.0-or-later and a REUSE.toml annotation pass (%s)" % p)
        put("d.c", "// SPDX-License-Identifier: GPL-2.0-only\n")
        put("e.c", "int x;\n")
        put("f.c", "// SPDX-License-Identifier: Apache-2.0\n")
        subprocess.run(["git", "-C", tmp, "add", "-A"], check=True)
        p, _ = check(tmp)
        ok(any(s.startswith("d.c: GPL-2.0-only") for s in p), "GPL-2.0-only fails: it can't become GPLv3")
        ok(any(s.startswith("e.c: no license") for s in p), "a file without a notice fails")
        ok(any(s.startswith("LICENSES/Apache-2.0.txt") for s in p), "a license without its text in LICENSES/ fails")
    finally:
        shutil.rmtree(tmp)
    print("license_policy self-test %s (%d failures)" % ("FAILED" if fails else "PASSED", len(fails)))
    return 1 if fails else 0


def main(argv):
    if argv[1:] == ["--self-test"]:
        return self_test()
    problems, count = check(ROOT)
    for p in problems:
        print(p)
    print("license_policy: %d files, %s" % (count, "%d problems" % len(problems) if problems else
                                             "every license combines into GPL-3.0-or-later"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
