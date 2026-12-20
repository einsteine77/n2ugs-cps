#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# Copyright (c) 2026 N2UGS (changes: the fork's license policy)
#
# The license check (docs/CLEANROOM.md, "License policy of this fork"). This fork is GPL-3.0-or-later as a whole: a
# file may carry any license that combines into a GPL-3.0-or-later work (the upstream files' MIT, the fork's own
# GPL-3.0-or-later, a vendored library's LGPL or BSD), so a GPL notice is no longer a finding. It fails on:
#
# 1. markers of code whose license can't be combined into it, outside docs/ and LICENSES/: the aftermarket firmware
#    whose license forbids commercial use and its authors (docs/CLEANROOM.md), Micrium, and the C-SKY SDK. The
#    README's Acknowledgements section names people on purpose and is skipped. The qdmr codeplug files use qdmr's
#    YAML keys (openGD77 blocks), which must match what qdmr writes and reads; they name the key, not any code.
#    Jonathan Naylor's (G4KLX) MMDVM projects are GPL-2.0-or-later, which combines into GPL-3.0-or-later, so naming
#    them for interoperability is no finding; copying code is still governed by docs/CLEANROOM.md
# 2. a source file without a license, or with one that can't be combined into GPL-3.0-or-later, or a license whose
#    text isn't in LICENSES/ (tools/license_policy.py)
# 3. a private project's names anywhere
cd "$(dirname "$0")/.." || exit 2
pattern='commercial purposes|Micrium|Roger Clark|VK3KYY|Kai Ludwig|DG4KLU|F1RMB|Caujolle|G4EML|DL4LEX|open[g]d77|Hangzhou C-SKY|Wang Huibin'
hits=$(git ls-files | grep -Ev '^(docs/|LICENSES/|FORKING.md|PROVENANCE.md|README.md|tools/license_grep.sh|tools/codeplug_port\.py$|site/static/js/codeplug/qdmr\.js$|site/tests/qdmr\.test\.mjs$)' |
       xargs grep -niIE "$pattern" 2>/dev/null)
readme=$(awk '/^## /{skip=($0=="## Acknowledgements")} !skip{print FILENAME":"FNR":"$0}' README.md |
         grep -iE "$pattern")
hits=$(printf '%s\n%s' "$hits" "$readme" | sed '/^$/d')
if [ -n "$hits" ]; then
    echo "$hits"
    echo "license_grep: markers found" >&2
    exit 1
fi
# Every source file's license combines into the fork's GPL-3.0-or-later. REUSE.toml is TOML: Python 3.11 or later
PY=$(tools/rfoundry_python.sh) || { echo "license_grep: no Python 3.11 or later for tools/license_policy.py" >&2; exit 1; }
if ! "$PY" tools/license_policy.py > /tmp/license_policy.$$ 2>&1; then
    grep -v '^license_policy:' /tmp/license_policy.$$ | head -40
    tail -1 /tmp/license_policy.$$
    rm -f /tmp/license_policy.$$
    echo "license_grep: files whose license doesn't fit the fork's GPL-3.0-or-later" >&2
    exit 1
fi
rm -f /tmp/license_policy.$$
# A private project's names: no tracked file mentions them, docs included
priv=$(git ls-files | grep -v '^tools/license_grep.sh$' | xargs grep -niIE 'radiodesk|\brfgw\b' 2>/dev/null)
if [ -n "$priv" ]; then
    echo "$priv"
    echo "license_grep: private project names found" >&2
    exit 1
fi
echo "license_grep: clean (every license combines into GPL-3.0-or-later)"
