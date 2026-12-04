#!/bin/bash
# What a coordinator needs to pick up where the last one stopped.

set -euo pipefail

state=$(git rev-parse --git-path autopilot/state.md)
shared="$(git rev-parse --git-common-dir)/worktrees/FeatherOS-gui/autopilot"

show() {
    local title=$1 file=$2
    shift 2
    echo "== $title"
    if [[ -f "$file" ]]; then
        "$@" "$file" | cut -c1-600
    else
        echo "(none)"
    fi
}

echo "== branch: $(git branch --show-current)"
git status --short
show "state.md" "$state" cat
show "lanes.md (last 8)" "$shared/lanes.md" tail -n 8
show "night/summary.txt" "$shared/night/summary.txt" head -n 15
