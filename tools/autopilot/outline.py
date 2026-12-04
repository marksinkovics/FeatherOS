#!/usr/bin/env python3
"""Outline of source files: outline.py <file>... ("line: signature")."""

import ast
import re
import sys

WIDTH = 100
# Comments, strings and character literals (not the ' of 1'000'000).
NOISE = re.compile(
    r'//(?:\\\n|[^\n])*|/\*.*?\*/|R"([^(\s]*)\(.*?\)\1"|"(?:\\.|[^"\\\n])*"'
    r"|(?<![0-9A-Za-z_])'(?:\\.|[^'\\\n])+'",
    re.S,
)
PREPROCESSOR = re.compile(r"^[ \t]*#(?:.*\\\n)*.*", re.M)
TYPE = re.compile(r"^(?:typedef\s+)?(?:class|struct|union|enum)\b")
TRANSPARENT = re.compile(r'^(?:inline\s+)?namespace\b|^extern\s*""')
CONTROL = re.compile(
    r"^(?:if|for|while|switch|do|else|return|static_assert|using|typedef)\b"
)


def blank(match):
    text = match.group(0)
    quote = '""' if text[0] in "\"R'" else " "
    return quote + "\n" * text.count("\n")


def strip_prefixes(head):
    head = head.strip()
    while True:
        shorter = re.sub(
            r"^(?:(?:public|private|protected)\s*:|\[\[.*?\]\]|template\s*<(?:[^<>]|<(?:[^<>]|<[^<>]*>)*>)*>)\s*",
            "",
            head,
        )
        if shorter == head:
            return head
        head = shorter


def is_function(head):
    if "(" not in head or CONTROL.match(head):
        return False
    before = head.split("(", 1)[0]
    return "operator" in before or "=" not in before


def outline_cxx(text, declarations):
    text = PREPROCESSOR.sub(
        lambda m: "\n" * m.group(0).count("\n"), NOISE.sub(blank, text)
    )
    scopes = []  # True where entries are recorded (namespace and type bodies)
    head, start, line, parens = "", 0, 1, 0
    for char in text:
        if char == "\n":
            line += 1
        visible = all(scopes)
        if char == "(":
            parens += 1
        elif char == ")":
            parens = max(0, parens - 1)
        if parens == 0 and char in "{};":
            signature = strip_prefixes(" ".join(head.split()))
            entry = None
            if char == "{":
                if TRANSPARENT.match(signature):
                    scopes.append(True)
                elif TYPE.match(signature) and not signature.split("<")[
                    0
                ].endswith(")"):
                    entry = signature
                    scopes.append(
                        not re.match(r"(?:typedef\s+)?enum\b", signature)
                    )
                else:
                    if is_function(signature):
                        entry = signature
                    scopes.append(False)
            elif char == "}":
                if scopes:
                    scopes.pop()
            elif declarations and is_function(signature):
                entry = signature
            if entry and visible:
                depth = sum(1 for _ in scopes) - (char == "{")
                yield start, "  " * max(0, depth - 1) + entry
            head = ""
            continue
        if not head.strip():
            if char.isspace():
                continue
            head, start = "", line
        head += char
        if re.fullmatch(r"(?:public|private|protected):", head):
            head = ""


def outline_python(text):
    def walk(node, depth):
        for child in ast.iter_child_nodes(node):
            if isinstance(child, ast.ClassDef):
                yield child.lineno, "  " * depth + f"class {child.name}"
                yield from walk(child, depth + 1)
            elif isinstance(child, (ast.FunctionDef, ast.AsyncFunctionDef)):
                args = ", ".join(a.arg for a in child.args.args)
                yield child.lineno, "  " * depth + f"def {child.name}({args})"
            else:
                yield from walk(child, depth)

    yield from walk(ast.parse(text), 0)


def outline_markdown(text):
    fenced = False
    for number, line in enumerate(text.splitlines(), 1):
        if line.lstrip().startswith("```"):
            fenced = not fenced
        elif not fenced and re.match(r"#{1,6} ", line):
            yield number, line


def outline(path):
    with open(path, encoding="utf-8", errors="replace") as file:
        text = file.read()
    if path.endswith(".md"):
        return outline_markdown(text)
    if path.endswith(".py"):
        return outline_python(text)
    return outline_cxx(
        text, declarations=not path.endswith((".c", ".cpp", ".cc"))
    )


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    status = 0
    for path in sys.argv[1:]:
        if len(sys.argv) > 2:
            print(f"== {path}")
        try:
            for number, entry in outline(path):
                print(f"{number}: {entry[:WIDTH]}")
        except (OSError, SyntaxError) as error:
            print(f"{path}: {error}", file=sys.stderr)
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
