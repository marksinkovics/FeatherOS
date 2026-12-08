#!/bin/bash
# Review summary of the uncommitted tree (staged, unstaged and untracked).

set -euo pipefail

cd -- "$(git rev-parse --show-toplevel)"
echo "== status"
git status --short
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

# A scratch index makes untracked files part of the diff without touching the real one.
index=$(git rev-parse --git-path index)
cp -- "$index" "$tmp/index"
export GIT_INDEX_FILE="$tmp/index"
git add --intent-to-add -- .

diff_head() {
    git -c core.quotepath=off diff --no-color --no-ext-diff -M HEAD "$@"
}

# "file:line: text" for every added line.
diff_head -U0 --src-prefix=a/ --dst-prefix=b/ | awk '
    /^diff --git / { header = 1; next }
    header && /^\+\+\+ / { file = substr($0, 7); next }
    /^@@ / { header = 0; split($3, at, ","); line = substr(at[1], 2) + 0; next }
    !header && /^\+/ { printf "%s:%d: %s\n", file, line++, substr($0, 2) }
' >"$tmp/added"

section() {
    local title=$1 pattern=$2 count
    count=$(grep -cE "$pattern" "$tmp/added" || true)
    echo "== $title: $count"
    { grep -E "$pattern" "$tmp/added" || true; } | awk 'NR <= 40 { print substr($0, 1, 160) }
        END { if (NR > 40) printf "... %d more\n", NR - 40 }'
}

echo "== diff stat"
diff_head --stat | tail -40
echo "== header diffs"
diff_head -- '*.h'
c_file='^[^:]+\.(h|hpp|c|cc|cpp|S|swift):[0-9]+: '
script_file='^[^:]+\.(py|sh|cmake|txt):[0-9]+: '
section "added comment lines" "$c_file([[:space:]]*(//|/\*|\*([[:space:]]|$))|.*[;{})][[:space:]]+//)|${script_file}[[:space:]]*#([^!]|$)"
section "added debug prints" "$c_file.*((^|[^A-Za-z0-9_])(printf|fprintf|dprintf|puts|print|debugPrint|KLog[A-Za-z]*)[[:space:]]*\(|std::c(out|err))|${script_file}[[:space:]]*(print\(.*(DEBUG|debug)|breakpoint\(|set -x)"
section "added TODOs and disabled tests" ':[0-9]+: .*(TODO|FIXME|XXX|HACK|DISABLED|#if 0|"[^"]*\[\.|\[!(mayfail|shouldfail)\]|(^|[^A-Za-z_])SKIP\(|mark\.skip|unittest\.skip)'
echo "== over 400 changed lines"
diff_head --numstat | awk -F'\t' '$1 + $2 > 400 { printf "%s +%s -%s\n", $3, $1, $2 }'
