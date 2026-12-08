#!/usr/bin/env python3
"""Records a finished plan task: tick, log, quality row, budget. No commit."""

import argparse
import glob
import json
import os
import re
import subprocess
import sys
from datetime import date

USAGE_SCRIPT = "~/.claude-personal/skills/autopilot/scripts/usage.py"
POLL = re.compile(
    r"(?:^|[;&|(\n]|\bdo|\bthen)\s*(?:sleep|ps)(?:\s|$)"
    r"|\btail\b[^;&|\n]*(?:\.log\b|\.out(?:put)?\b|\.txt\b)"
)
READER = re.compile(r"(?:^|[;&|(\n])\s*(?:sed|cat|head|grep)\s")


def git(*args):
    return subprocess.run(
        ["git", *args], check=True, capture_output=True, text=True
    ).stdout.strip()


def agent_transcripts(task):
    """The task's subagent transcripts and their project directory.

    The coordinator may have run in any worktree of the repository, so each
    one's project directory is searched; the most recently written one wins.
    """
    pattern = re.compile(rf"^{re.escape(task)}\b", re.IGNORECASE)
    roots = [
        os.environ.get("CLAUDE_CONFIG_DIR", ""),
        *glob.glob(os.path.expanduser("~/.claude*")),
    ]
    found = {}
    for line in git("worktree", "list", "--porcelain").splitlines():
        if not line.startswith("worktree "):
            continue
        slug = re.sub(r"[^A-Za-z0-9]", "-", line[len("worktree ") :])
        for root in filter(None, roots):
            project = os.path.join(root, "projects", slug)
            for meta in glob.glob(
                os.path.join(project, "*", "subagents", "*.meta.json")
            ):
                transcript = meta[: -len(".meta.json")] + ".jsonl"
                with open(meta) as file:
                    description = json.load(file).get("description", "")
                if pattern.search(description) and os.path.exists(transcript):
                    found.setdefault(os.path.realpath(project), set()).add(
                        transcript
                    )
    if not found:
        return None, []
    project = max(found, key=lambda p: max(map(os.path.getmtime, found[p])))
    return project, sorted(found[project])


def run_usage(project, task, *extra):
    script = os.path.expanduser(
        os.environ.get("AUTOPILOT_USAGE", USAGE_SCRIPT)
    )
    command = [
        sys.executable,
        script,
        "--dir",
        project,
        "--task",
        task,
        "--agents-only",
        *extra,
    ]
    result = subprocess.run(command, capture_output=True, text=True)
    return result.stdout if result.returncode == 0 else ""


def tool_activity(transcripts):
    """Returns (polling Bash commands, characters read or searched)."""
    polls = characters = 0
    for path in transcripts:
        readers, seen = set(), set()
        with open(path) as file:
            for line in file:
                try:
                    content = (json.loads(line).get("message") or {}).get(
                        "content"
                    )
                except json.JSONDecodeError:
                    continue
                for block in content if isinstance(content, list) else []:
                    if (
                        block.get("type") == "tool_use"
                        and block.get("id") not in seen
                    ):
                        seen.add(block.get("id"))
                        name = block.get("name")
                        command = str(
                            block.get("input", {}).get("command", "")
                        )
                        if name == "Bash" and POLL.search(command):
                            polls += 1
                        if name in ("Read", "Grep") or (
                            name == "Bash" and READER.search(command)
                        ):
                            readers.add(block.get("id"))
                    elif (
                        block.get("type") == "tool_result"
                        and block.get("tool_use_id") in readers
                    ):
                        result = block.get("content")
                        if isinstance(result, list):
                            result = "".join(
                                part.get("text", "") for part in result
                            )
                        characters += len(result or "")
    return polls, characters


def usage_of(prefix, task):
    """Returns (quality-log cell, budget line)."""
    # The skill names agents "<task>: ...", so the bare id comes first.
    for name in (task, f"{prefix}-{task}"):
        project, transcripts = agent_transcripts(name)
        if not project:
            continue
        row = run_usage(project, name, "--row").strip()
        if not row:
            continue
        report = run_usage(project, name).splitlines()
        calls = sum(
            int(line.split()[-1])
            for line in report
            if line.startswith("agents ") and line.split()[-1].isdigit()
        )
        polls, characters = tool_activity(transcripts)
        budget = (
            f"budget {task}: {row.split(':')[0]}, {calls} calls, "
            f"polls {polls}, read ktok {characters / 4000:.0f}"
        )
        other = f"{prefix}-{task}"
        if name == task and agent_transcripts(other)[0]:
            print(
                f"note: agents named {other!r} also exist and are not counted"
            )
        return row, budget
    return "-", f"budget {task}: -, - calls, polls -, read ktok -"


def section(lines, heading, path):
    """A "## " section's start, and the index after its last non-blank line."""
    if heading not in lines:
        sys.exit(f"{path}: no {heading!r} section")
    start = lines.index(heading)
    end = next(
        (
            i
            for i in range(start + 1, len(lines))
            if lines[i].startswith("## ")
        ),
        len(lines),
    )
    while not lines[end - 1].strip():
        end -= 1
    return start, end


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plan", required=True)
    parser.add_argument("--task", required=True)
    parser.add_argument("--title", required=True)
    parser.add_argument("--log", required=True)
    parser.add_argument(
        "--model", required=True, help='for example "sonnet (high)"'
    )
    parser.add_argument("--rounds", required=True, type=int)
    parser.add_argument("--mutations", default="-")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    with open(args.plan, encoding="utf-8") as file:
        lines = file.read().split("\n")
    prefix = os.path.splitext(os.path.basename(args.plan))[0]
    label = prefix.upper() if re.fullmatch(r"m\d+\w?", prefix) else prefix

    box = f"- [ ] {args.task}."
    ticks = [i for i, line in enumerate(lines) if line.startswith(box)]
    if len(ticks) != 1:
        sys.exit(
            f"{args.plan}: {len(ticks)} lines start with {box!r}, expected 1"
        )
    lines[ticks[0]] = "- [x]" + lines[ticks[0]][len("- [ ]") :]
    added = [f"tick {args.task} (line {ticks[0] + 1})"]

    model = re.sub(r"[()]", "", args.model)
    rounds = f"{args.rounds} fix round{'' if args.rounds == 1 else 's'}"
    today = date.today().isoformat()
    entry = f"- {args.task} ({today}, {model}, {rounds}): {args.log}"
    _, end = section(lines, "## Run log", args.plan)
    # An empty section keeps the blank line after its heading.
    lines[end:end] = (
        ["", entry] if lines[end - 1].startswith("## ") else [entry]
    )
    added.append(entry)

    cell, budget = usage_of(prefix, args.task)
    if "## Quality log rows" in lines:
        start, end = section(lines, "## Quality log rows", args.plan)
        table = [i for i in range(start, end) if lines[i].startswith("|")]
        at = table[-1] + 1 if table else end
        row = (
            f"| {prefix}-{args.task} | {label} {args.task} {args.title} "
            f"| {label}.md | {args.model} | {args.rounds} "
            f"| {args.mutations} | | {cell} |"
        )
        lines.insert(at, row)
        added.append(row)

    common = git("rev-parse", "--git-common-dir")
    lanes = os.path.join(
        common, "worktrees", "FeatherOS-gui", "autopilot", "lanes.md"
    )
    if not os.path.isdir(os.path.dirname(lanes)):
        sys.exit(f"missing directory for {lanes}")

    if not args.dry_run:
        with open(args.plan, "w", encoding="utf-8") as file:
            file.write("\n".join(lines))
        with open(lanes, "a", encoding="utf-8") as file:
            file.write(budget + "\n")

    verb = "dry run, would change" if args.dry_run else "changed"
    print(f"{verb} {args.plan}:")
    print("\n".join(added))
    print(f"lanes.md: {budget}")


if __name__ == "__main__":
    main()
