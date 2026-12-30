#!/usr/bin/env python3
"""Checks docs/books/sdk: index.txt, the front matter of every topic, topic
links, closed fences, sample names, and that each swift block is paired with a
cpp block (or followed by a note that the other language has no equivalent)."""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "docs" / "books" / "sdk"
SAMPLES = ROOT / "tools" / "usb_projects"
LANGUAGES = {"swift", "cpp", "shell", "text"}
TAGS = {"", "new", "soon"}
FRONT_KEYS = ("title", "lede", "chips")
REFERENCE_TOPICS = {"posix", "syscalls", "ui-ref"}
NO_EQUIVALENT = re.compile(
    r"no (swift|c\+\+)\b|no equivalent|has no (swift|c\+\+)", re.IGNORECASE
)


def read_index(errors):
    ids = {}
    lines = (BOOK / "index.txt").read_text().splitlines()
    if (
        not lines
        or not lines[0].startswith("title: ")
        or not lines[0][7:].strip()
    ):
        errors.append("index.txt: the first line must be 'title: ...'")
    group = None
    for number, line in enumerate(lines[1:], 2):
        if not line.strip():
            continue
        if line.startswith("# "):
            group = line[2:].strip()
            continue
        parts = [part.strip() for part in line.split("|")]
        if len(parts) not in (2, 3) or not parts[0] or not parts[1]:
            errors.append(f"index.txt:{number}: bad line {line!r}")
            continue
        if group is None:
            errors.append(f"index.txt:{number}: topic before the first group")
        if len(parts) == 3 and parts[2] not in TAGS:
            errors.append(f"index.txt:{number}: unknown tag {parts[2]!r}")
        if parts[0] in ids:
            errors.append(f"index.txt:{number}: duplicate id {parts[0]}")
        ids[parts[0]] = parts[1]
    return ids


def split_blocks(path, text, errors):
    """Items of the body: ('code', language, line) or ('text', text, line)."""
    items = []
    fence = None
    for number, line in enumerate(text.splitlines(), 1):
        if fence is None:
            match = re.match(r"```(\S*)(?:\s+file=(\S+))?\s*$", line)
            if line.startswith("```"):
                if not match or match.group(1) not in LANGUAGES:
                    errors.append(f"{path}:{number}: bad fence {line!r}")
                    language = ""
                else:
                    language = match.group(1)
                fence = (language, number)
                items.append(("code", language, number))
            elif line.strip():
                items.append(("text", line, number))
        elif line.startswith("```"):
            fence = None
    if fence is not None:
        errors.append(f"{path}:{fence[1]}: fence is not closed")
    return items


def check_pairs(path, items, errors):
    paired = set()
    for position, (kind, language, number) in enumerate(items):
        if kind != "code" or language not in ("swift", "cpp"):
            continue
        other = "cpp" if language == "swift" else "swift"
        before = items[position - 1] if position else None
        after = items[position + 1] if position + 1 < len(items) else None
        if (
            before
            and before[0] == "code"
            and before[1] == other
            and before[2] in paired
        ):
            continue
        if after and after[0] == "code" and after[1] == other:
            paired.add(number)
            continue
        if (
            after
            and after[0] == "text"
            and after[1].startswith(("> **Note**", "> **Warning**"))
        ):
            if NO_EQUIVALENT.search(after[1]):
                continue
        errors.append(
            f"{path}:{number}: {language} block has no {other} partner or note"
        )


def check_topic(path, ids, errors):
    text = (ROOT / path).read_text()
    lines = text.splitlines()
    keys = {}
    index = 0
    while index < len(lines) and lines[index].strip():
        key, _, value = lines[index].partition(":")
        keys[key.strip()] = value.strip()
        index += 1
    for key in FRONT_KEYS:
        if not keys.get(key):
            errors.append(f"{path}: front matter lacks '{key}:'")
    if index >= len(lines):
        errors.append(f"{path}: no blank line after the front matter")
    body = "\n".join(lines[index:])
    items = split_blocks(path, body, errors)
    check_pairs(path, items, errors)
    prose = re.sub(r"```.*?```", "", body, flags=re.DOTALL)
    headings = re.findall(r"^## (.+?)\s*$", prose, flags=re.MULTILINE)
    if not headings:
        errors.append(f"{path}: no '## ' heading")
    elif Path(path).stem not in REFERENCE_TOPICS and (
        "Typical errors" not in headings
    ):
        errors.append(f"{path}: no '## Typical errors' heading")
    if len(headings) != len(set(headings)):
        errors.append(f"{path}: duplicate '## ' heading")
    for target in re.findall(r"\]\(topic:([^)]*)\)", prose):
        if target not in ids:
            errors.append(f"{path}: link to unknown topic {target!r}")
    for name in re.findall(
        r"^\{\{sample ([^}]*)\}\}\s*$", prose, flags=re.MULTILINE
    ):
        if not (SAMPLES / name.strip()).is_dir():
            errors.append(f"{path}: unknown sample {name!r}")
    for line in prose.splitlines():
        if (
            line.startswith("|")
            or "![" in line
            or re.search(r"</?[a-zA-Z][^>]*>", re.sub(r"`[^`]*`", "", line))
        ):
            snippet = line.strip()[:40]
            errors.append(
                f"{path}: table, image or HTML in prose: {snippet!r}"
            )


def main():
    errors = []
    ids = read_index(errors)
    for path in sorted(BOOK.glob("*.md")):
        if path.stem not in ids:
            errors.append(f"{path}: not listed in index.txt")
        check_topic(path.relative_to(ROOT), ids, errors)
    for line in (BOOK / "index.txt").read_text().splitlines():
        parts = [part.strip() for part in line.split("|")]
        if len(parts) < 2 or line.startswith("#"):
            continue
        has_file = (BOOK / f"{parts[0]}.md").is_file()
        soon = len(parts) == 3 and parts[2] == "soon"
        if soon and has_file:
            errors.append(f"index.txt: {parts[0]} has a file but is 'soon'")
        if not soon and not has_file:
            errors.append(f"index.txt: {parts[0]} has no {parts[0]}.md")
    for error in errors:
        print(f"check_sdk_book: {error}", file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
