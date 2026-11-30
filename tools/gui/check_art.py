#!/usr/bin/env python3
"""Checks the artwork (CTests gui.files and gui.prototype).

check_art.py files      initramfs/gui: SHA256SUMS, the outlines file parses
                        with fvol.py, and every drawing the sources (icons,
                        feather, pointers with their hotspots) and the C++
                        code ask for exists
check_art.py prototype  tools/gui/art/icons.json, feather.json,
                        wallpaper.json and boot.json equal the prototype's
                        P table, VANE, featherSvg, wallpaper and boot()
                        with its CSS; tools/gui/boot_samples.txt is what
                        boot.py makes of boot.json and keeps the pins of
                        docs/design/M38.md section 6 (T1)

The script reports a failure and never changes a file."""

from __future__ import annotations

import ast
import hashlib
import json
import math
import re
import sys
from fractions import Fraction
from pathlib import Path

import boot
import fvol
import outlines

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
ART = HERE / "art"
GUI = ROOT / "initramfs" / "gui"
UI_SOURCES = ROOT / "src" / "user" / "ui"
PROTOTYPE = ROOT / "docs" / "design" / "gui" / "prototype.html"

GLYPH_PREFIX = "glyph."
FEATHER_NAME = "feather"
WALLPAPER_NAME = "wallpaper"


def check_sums() -> list[str]:
    sums = GUI / "SHA256SUMS"
    if not sums.exists():
        return ["initramfs/gui/SHA256SUMS is missing"]
    listed = {}
    for line in sums.read_text(encoding="utf-8").splitlines():
        digest, _, name = line.partition("  ")
        listed[name] = digest
    problems = []
    for name, digest in sorted(listed.items()):
        path = GUI / name
        if not path.exists():
            problems.append(f"SHA256SUMS lists {name}, which is missing")
        elif hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            problems.append(f"{name} does not match SHA256SUMS")
    for path in sorted(GUI.iterdir()):
        if path.name != "SHA256SUMS" and path.name not in listed:
            problems.append(f"{path.name} is not in SHA256SUMS")
    return problems


def wanted_names() -> dict[str, str]:
    """Drawing name -> who asks for it."""
    icons = json.loads((ART / "icons.json").read_text(encoding="utf-8"))
    wanted = {
        GLYPH_PREFIX + glyph["name"]: "icons.json" for glyph in icons["glyphs"]
    }
    wanted[FEATHER_NAME] = "feather.json"
    wanted[WALLPAPER_NAME] = "wallpaper.json"
    for cursor in outlines.pointer_sources():
        for name in outlines.pointer_drawing_names(cursor["name"]):
            wanted[name] = "cursors.json"
    for path in sorted(UI_SOURCES.glob("*.cpp")):
        for name in re.findall(
            r'\.Find\("([^"]+)"\)', path.read_text("utf-8")
        ):
            wanted.setdefault(name, path.name)
    return wanted


def check_files() -> list[str]:
    problems = check_sums()
    path = GUI / "outlines.fvo"
    if not path.exists():
        return problems + ["initramfs/gui/outlines.fvo is missing"]
    try:
        drawings = fvol.read(path.read_bytes())
    except fvol.FvolError as error:
        return problems + [f"outlines.fvo is refused: {error}"]
    have = {drawing.name for drawing in drawings}
    for drawing in drawings:
        if drawing.name.startswith(outlines.POINTER_PREFIX) and (
            drawing.hotspot is None
        ):
            problems.append(f"{drawing.name} has no hotspot")
    for name, who in sorted(wanted_names().items()):
        if name not in have:
            problems.append(f"{who} asks for {name}, which the file lacks")
    return problems


BOOT_SOURCE = HERE / "boot.py"
BOOT_FUNCTION = re.compile(r"function boot\(done\) \{.*?\n\}\n", re.S)
KEYFRAME_UNITS = {
    "bx": ("translateX", "px"),
    "by": ("translateY", "px"),
    "br": ("rotate", "deg"),
}
ANIMATION_KEYWORDS = {"both", "forwards"}
EASING_WORDS = (
    r"cubic-bezier\([^)]*\)|ease-in-out|ease-in|ease-out|ease|linear"
)
REFERENCE_STEPS = 48


class PrototypeError(Exception):
    pass


def css_rule(text: str, selector: str) -> dict[str, str]:
    match = re.search(
        r"(?:^|[}\n])" + re.escape(selector) + r"\{([^}]*)\}", text
    )
    if match is None:
        raise PrototypeError(f"the prototype has no rule {selector}")
    declarations = {}
    for part in match.group(1).split(";"):
        name, _, value = part.partition(":")
        if name.strip():
            declarations[name.strip()] = value.strip()
    return declarations


def css_keyframes(text: str, name: str) -> list[tuple[int, dict]]:
    match = re.search(
        r"@keyframes " + name + r"\{((?:[^{}]|\{[^{}]*\})*)\}", text
    )
    if match is None:
        raise PrototypeError(f"the prototype has no @keyframes {name}")
    frames = []
    for selectors, body in re.findall(r"([^{}]+)\{([^}]*)\}", match.group(1)):
        declarations = {}
        for part in body.split(";"):
            key, _, value = part.partition(":")
            if key.strip():
                declarations[key.strip()] = value.strip()
        for selector in selectors.split(","):
            selector = selector.strip()
            at = {"from": 0, "to": 100}.get(selector)
            if at is None:
                at = int(selector.rstrip("%"))
            frames.append((at, declarations))
    return sorted(frames, key=lambda frame: frame[0])


def css_number(text: str, unit: str) -> float:
    if not text.endswith(unit):
        raise PrototypeError(f"{text!r} is not in {unit}")
    return float(text[: len(text) - len(unit)])


def css_ms(text: str) -> int:
    if text.endswith("ms"):
        return round(float(text[:-2]))
    return round(css_number(text, "s") * 1000)


def css_animations(value: str) -> dict[str, dict]:
    out = {}
    for one in re.split(r",(?![^(]*\))", value):
        rest = one.strip()
        times = re.findall(r"(?<![\w.-])[\d.]+m?s(?![\w])", rest)
        easing = re.findall(EASING_WORDS, rest)
        rest = re.sub(EASING_WORDS, " ", rest)
        rest = re.sub(r"(?<![\w.-])[\d.]+m?s(?![\w])", " ", rest)
        words = [w for w in rest.split() if w not in ANIMATION_KEYWORDS]
        if len(words) != 1 or not 1 <= len(times) <= 2 or len(easing) > 1:
            raise PrototypeError(
                f"animation {one.strip()!r} is not understood"
            )
        out[words[0]] = {
            "duration_ms": css_ms(times[0]),
            "delay_ms": css_ms(times[1]) if len(times) == 2 else 0,
            "easing": easing[0] if easing else "ease",
        }
    return out


def moving_animation(text: str, name: str, animation: dict) -> dict:
    keyframes = []
    function, unit = KEYFRAME_UNITS[name]
    for at, declarations in css_keyframes(text, name):
        transform = declarations["transform"]
        if transform == "none":
            value = 0.0
        else:
            match = re.fullmatch(
                function + r"\((-?[\d.]+)" + unit + r"\)", transform
            )
            if match is None:
                raise PrototypeError(f"@keyframes {name} has {transform!r}")
            value = float(match.group(1))
        frame = {"at": at, "value": value}
        if "animation-timing-function" in declarations:
            frame["easing"] = declarations["animation-timing-function"]
        keyframes.append(frame)
    return {
        "duration_ms": animation["duration_ms"],
        "easing": animation["easing"],
        "keyframes": keyframes,
    }


def parse_boot_prototype(text: str) -> dict:
    """boot.json's content, read from boot() and the CSS of #boot."""
    function = BOOT_FUNCTION.search(text)
    if function is None:
        raise PrototypeError("the prototype has no boot()")
    body = function.group(0)
    boot_rule = css_rule(text, "#boot")
    vane = re.search(r"const VANE = '([^']*)'", text).group(1)
    svg = re.search(
        r'<svg width="(\d+)" height="(\d+)" viewBox="0 0 (\d+) (\d+)" '
        r'style="overflow:visible"><path class="vane" d="\$\{VANE\}"/>'
        r'<path class="barb" d="([^"]*)"/><path class="rach" d="([^"]*)"/>',
        body,
    )
    if svg is None or len({svg.group(1), svg.group(2)}) != 1:
        raise PrototypeError("boot()'s feather svg is not as expected")
    fall = css_rule(text, ".bfall")
    if (fall["width"], fall["height"]) != (f"{svg.group(1)}px",) * 2:
        raise PrototypeError(".bfall is not the svg's size")
    animations = {}
    for selector in (".bdrop", ".bfeather", ".brot", ".bshadow", ".b-wm"):
        animations.update(
            css_animations(css_rule(text, selector)["animation"])
        )
    origin = re.fullmatch(
        r"(\d+)% (\d+)%", css_rule(text, ".brot")["transform-origin"]
    )
    shadow_rule = css_rule(text, ".bshadow")
    shadow_frames = []
    for at, declarations in css_keyframes(text, "bshadow"):
        scale = re.fullmatch(r"scaleX\(([\d.]+)\)", declarations["transform"])
        shadow_frames.append(
            {
                "at": at,
                "opacity": float(declarations["opacity"]),
                "scale": float(scale.group(1)),
            }
        )
    fade = {at: d for at, d in css_keyframes(text, "bfade")}
    fade_in = {at: d for at, d in css_keyframes(text, "fadeIn")}
    word = css_rule(text, "#boot .bm")
    word_rule = css_rule(text, ".b-wm")
    wordmark = re.search(r'<div class="bm b-wm">([^<]*)</div>', body).group(1)
    track = css_rule(text, "#bpbar")
    track_width = re.fullmatch(r"min\((\d+)px,(\d+)%\)", track["width"])
    transition = re.fullmatch(
        r"width (\d+)ms (\w+)", css_rule(text, "#bpbar i")["transition"]
    )
    log = css_rule(text, "#blog")
    log_font = re.fullmatch(r"(\d+)px/(\d+)px var\(--mono\)", log["font"])
    stages_line = re.search(r"const stages = (\[\[.*?\]\]);", body).group(1)
    stages = [
        {"at_ms": int(t), "text": s, "percent": int(p)}
        for t, s, p in re.findall(r"\[(\d+),'([^']*)',(\d+)\]", stages_line)
    ]
    return {
        "colors": {
            "background": boot_rule["background"],
            "wordmark": boot_rule["color"],
            "vane": css_rule(text, "#boot .vane")["fill"],
            "barb": css_rule(text, "#boot .barb")["stroke"],
            "shaft": css_rule(text, "#boot .rach")["stroke"],
            "track": track["background"],
            "bar": css_rule(text, "#bpbar i")["background"],
            "stage": css_rule(text, "#bstage")["color"],
            "log": log["color"],
            "shadow": shadow_rule["background"],
        },
        "feather": {
            "size": int(svg.group(1)),
            "view_box": int(svg.group(3)),
            "origin_x_percent": int(origin.group(1)),
            "origin_y_percent": int(origin.group(2)),
            "vane": vane,
            "barbs": {
                "width": css_number(
                    css_rule(text, "#boot .barb")["stroke-width"], ""
                ),
                "path": svg.group(5),
            },
            "shaft": {
                "width": css_number(
                    css_rule(text, "#boot .rach")["stroke-width"], ""
                ),
                "path": svg.group(6),
            },
        },
        "x": moving_animation(text, "bx", animations["bx"]),
        "y": moving_animation(text, "by", animations["by"]),
        "angle": moving_animation(text, "br", animations["br"]),
        "fade": {
            "duration_ms": animations["bfade"]["duration_ms"],
            "easing": animations["bfade"]["easing"],
            "from": float(fade[0]["opacity"]),
            "to": float(fade[100]["opacity"]),
        },
        "shadow": {
            "left": css_number(shadow_rule["left"], "px"),
            "top": css_number(shadow_rule["top"], "px"),
            "width": css_number(shadow_rule["width"], "px"),
            "height": css_number(shadow_rule["height"], "px"),
            "duration_ms": animations["bshadow"]["duration_ms"],
            "easing": animations["bshadow"]["easing"],
            "keyframes": shadow_frames,
        },
        "wordmark": {
            "text": wordmark,
            "font_size": css_number(word["font-size"], "px"),
            "line_height": css_number(word["line-height"], "px"),
            "delay_ms": animations["fadeIn"]["delay_ms"],
            "duration_ms": animations["fadeIn"]["duration_ms"],
            "easing": animations["fadeIn"]["easing"],
            "from": float(word_rule["opacity"]),
            "to": float(fade_in[100]["opacity"]),
        },
        "column": {
            "gap": css_number(boot_rule["gap"], "px"),
            "padding": css_number(boot_rule["padding"], "px"),
        },
        "track": {
            "max_width": int(track_width.group(1)),
            "percent": int(track_width.group(2)),
            "height": css_number(track["height"], "px"),
            "radius": css_number(track["border-radius"], "px"),
            "transition_ms": int(transition.group(1)),
            "transition_easing": transition.group(2),
        },
        "stage_line": {
            "min_height": css_number(
                css_rule(text, "#bstage")["min-height"], "px"
            )
        },
        "log": {
            "left": css_number(log["left"], "px"),
            "right": css_number(log["right"], "px"),
            "bottom": css_number(log["bottom"], "px"),
            "max_height_percent": css_number(log["max-height"], "%"),
            "font_size": int(log_font.group(1)),
            "line_height": int(log_font.group(2)),
        },
        "stages": stages,
    }


def differences(have: object, want: object, where: str) -> list[str]:
    if isinstance(have, dict) and isinstance(want, dict):
        out = []
        for key in sorted(set(have) | set(want)):
            if key not in have or key not in want:
                side = "the art" if key in have else "the prototype"
                out.append(f"{where}.{key}: only {side} has it")
            else:
                out += differences(have[key], want[key], f"{where}.{key}")
        return out
    if isinstance(have, list) and isinstance(want, list):
        if len(have) != len(want):
            return [
                f"{where}: the art has {len(have)} entries,"
                f" the prototype {len(want)}"
            ]
        out = []
        for index, (a, b) in enumerate(zip(have, want)):
            out += differences(a, b, f"{where}[{index}]")
        return out
    if have != want or type(have) is bool or type(want) is bool:
        return [f"{where}: the art has {have!r}, the prototype has {want!r}"]
    return []


def parse_prototype(text: str) -> dict:
    table = re.search(r"const P = \{(.*?)\n\};", text, re.S).group(1)
    vane = re.search(r"const VANE = '([^']*)'", text).group(1)
    feather = re.search(
        r"function featherSvg\(s\) \{ return `(.*?)`; \}", text
    ).group(1)
    strokes = re.findall(
        r'<path fill="none" stroke="[^"]*" stroke-width="([\d.]+)"'
        r' stroke-linecap="round" d="([^"]*)"/>',
        feather,
    )
    return {
        "glyphs": re.findall(r"(\w+):'([^']*)'", table),
        "grid": re.search(
            r'class="i" width="\$\{s\}" height="\$\{s\}" '
            r'viewBox="0 0 (\d+) (\d+)"',
            text,
        ).groups(),
        "stroke_width": re.search(
            r"\n\.i\{[^}]*stroke-width:([\d.]+)", text
        ).group(1),
        "vane": vane,
        "feather_box": re.search(
            r'viewBox="0 0 (\d+) (\d+)"', feather
        ).groups(),
        "feather_fill": 'fill="currentColor" d="${VANE}"' in feather,
        "feather_strokes": strokes,
        "wallpaper": re.search(
            r'<svg id="wall" viewBox="0 0 (\d+) (\d+)"[^>]*>(.*?)</svg>',
            text,
            re.S,
        ).groups(),
    }


def check_prototype() -> list[str]:
    text = PROTOTYPE.read_text(encoding="utf-8")
    proto = parse_prototype(text)
    icons = json.loads((ART / "icons.json").read_text(encoding="utf-8"))
    feather = json.loads((ART / "feather.json").read_text(encoding="utf-8"))
    problems = []

    def expect(what: str, have: object, want: object) -> None:
        if have != want:
            problems.append(
                f"{what}: the art has {have!r}, the prototype has {want!r}"
            )

    drawn = [(n, p) for n, p in proto["glyphs"] if p]
    expect("glyphs", [(g["name"], g["path"]) for g in icons["glyphs"]], drawn)
    expect(
        "glyphs without a path (drawn by featherSvg)",
        [n for n, p in proto["glyphs"] if not p],
        [FEATHER_NAME],
    )
    side = str(icons["grid"])
    expect("grid", [side, side], list(proto["grid"]))
    expect(
        "glyph stroke width",
        float(icons["stroke_width"]),
        float(proto["stroke_width"]),
    )

    side = str(feather["view_box"])
    expect("feather view box", [side, side], list(proto["feather_box"]))
    items = feather["items"]
    expect(
        "feather vane",
        (items[0]["kind"], items[0]["paint"], items[0]["path"]),
        ("fill", "current", proto["vane"]),
    )
    expect(
        "feather vane is filled with currentColor", True, proto["feather_fill"]
    )
    expect(
        "feather strokes",
        [(str(float(i["width"])), i["path"]) for i in items[1:]],
        [(str(float(w)), d) for w, d in proto["feather_strokes"]],
    )
    wallpaper = json.loads(
        (ART / "wallpaper.json").read_text(encoding="utf-8")
    )
    width, height, body = proto["wallpaper"]
    expect(
        "wallpaper view box",
        [wallpaper["width"], wallpaper["height"]],
        [int(width), int(height)],
    )
    # Classes in the prototype's paint order -> the slot that carries each one.
    slot_of = {
        "f": "slot0",
        "r": "slot1",
        "a": "slot2",
        "b": "slot3",
        "c": "slot4",
    }
    expect(
        "wallpaper paths",
        [(i["paint"], i["path"]) for i in wallpaper["items"]],
        [
            (slot_of[c], d)
            for c, d in re.findall(r'<path class="(\w)" d="([^"]*)"', body)
        ],
    )
    return problems + check_boot(text)


def reference_easing(text: str, progress: Fraction) -> Fraction:
    """The easing in exact rational arithmetic, for comparing with boot.py."""
    if progress <= 0 or progress >= 1 or text == "linear":
        return min(max(progress, Fraction(0)), Fraction(1))
    named = {"ease": ".25,.1,.25,1", "ease-in": ".42,0,1,1"}
    numbers = named.get(text) or re.fullmatch(
        r"cubic-bezier\((.*)\)", text
    ).group(1)
    x1, y1, x2, y2 = (Fraction(n) for n in numbers.replace(" ", "").split(","))

    def axis(s: Fraction, first: Fraction, second: Fraction) -> Fraction:
        u = 1 - s
        return 3 * u * u * s * first + 3 * u * s * s * second + s * s * s

    low, high = Fraction(0), Fraction(1)
    for _ in range(REFERENCE_STEPS):
        middle = (low + high) / 2
        if axis(middle, x1, x2) < progress:
            low = middle
        else:
            high = middle
    return axis((low + high) / 2, y1, y2)


def reference_value(animation: dict, key: str, t_ms: int) -> Fraction:
    """The CSS value at `t_ms`: each segment eased by the timing function of
    the keyframe it starts at, else the animation's own."""
    frames = animation["keyframes"]
    duration = animation["duration_ms"]
    times = [Fraction(f["at"] * duration, 100) for f in frames]
    if t_ms >= times[-1]:
        return Fraction(frames[-1][key]).limit_denominator(10**6)
    for index in range(len(frames) - 1):
        if times[index] <= t_ms < times[index + 1]:
            progress = (Fraction(t_ms) - times[index]) / (
                times[index + 1] - times[index]
            )
            eased = reference_easing(
                frames[index].get("easing", animation["easing"]), progress
            )
            first = Fraction(str(frames[index][key]))
            last = Fraction(str(frames[index + 1][key]))
            return first + (last - first) * eased
    return Fraction(str(frames[0][key]))


def reference_span(animation: dict, delay_ms: int, t_ms: int) -> Fraction:
    start = Fraction(delay_ms)
    end = start + animation["duration_ms"]
    first = Fraction(str(animation["from"]))
    last = Fraction(str(animation["to"]))
    if t_ms <= start:
        return first
    if t_ms >= end:
        return last
    return first + (last - first) * reference_easing(
        animation["easing"], (Fraction(t_ms) - start) / (end - start)
    )


def quantize(value: Fraction, unit: int) -> int:
    return math.floor(value * unit + Fraction(1, 2))


def check_boot_reference(proto: dict, samples: list[dict]) -> list[str]:
    problems = []
    for sample in samples:
        t = sample["ms"]
        want = {
            "x": quantize(
                reference_value(proto["x"], "value", t), boot.OFFSET_UNIT
            ),
            "y": quantize(
                reference_value(proto["y"], "value", t), boot.OFFSET_UNIT
            ),
            "angle": quantize(
                reference_value(proto["angle"], "value", t), boot.ANGLE_UNIT
            ),
            "fade": quantize(
                reference_span(proto["fade"], 0, t), boot.BYTE_MAX
            ),
            "shadow_opacity": quantize(
                reference_value(proto["shadow"], "opacity", t),
                boot.FRACTION_UNIT,
            ),
            "shadow_scale": quantize(
                reference_value(proto["shadow"], "scale", t),
                boot.FRACTION_UNIT,
            ),
            "wordmark": quantize(
                reference_span(
                    proto["wordmark"], proto["wordmark"]["delay_ms"], t
                ),
                boot.BYTE_MAX,
            ),
        }
        for name, value in want.items():
            if abs(sample[name] - value) > 1:
                problems.append(
                    f"sample {sample['index']} {name}: boot.py gives"
                    f" {sample[name]}, the prototype's CSS gives {value}"
                )
    return problems


def check_boot_pins(art: dict, samples: list[dict]) -> list[str]:
    """Design M38 section 6, T1: what boot_samples.txt must show."""
    problems = []

    def expect(what: str, ok: bool) -> None:
        if not ok:
            problems.append(f"boot_samples.txt: {what}")

    last = samples[-1]
    expect("sample 0 is at 0 ms", samples[0]["ms"] == 0)
    expect("the last sample is at 2300 ms", last["ms"] == 2300)
    expect("there are 116 samples", len(samples) == 116)
    expect(
        "the samples are 20 ms apart",
        all(s["ms"] == s["index"] * boot.SAMPLE_MS for s in samples),
    )
    base = boot.base_ms(art) // boot.SAMPLE_MS
    expect("the 2.1 s animations end at sample 105", base == 105)
    expect(
        "from 2100 ms the pose is the logo, shadow and fade at rest",
        all(
            (s["x"], s["y"], s["angle"], s["fade"]) == (0, 0, 0, boot.BYTE_MAX)
            and s["shadow_opacity"] == round(0.4 * boot.FRACTION_UNIT)
            and s["shadow_scale"] == boot.FRACTION_UNIT
            for s in samples[base:]
        ),
    )
    expect("the angle is never below 0", all(s["angle"] >= 0 for s in samples))

    units = {
        "x": ("x", "value", boot.OFFSET_UNIT),
        "y": ("y", "value", boot.OFFSET_UNIT),
        "angle": ("angle", "value", boot.ANGLE_UNIT),
        "shadow_opacity": ("shadow", "opacity", boot.FRACTION_UNIT),
        "shadow_scale": ("shadow", "scale", boot.FRACTION_UNIT),
    }
    for column, (name, key, unit) in units.items():
        animation = art[name]
        frames = animation["keyframes"]
        duration = animation["duration_ms"]
        for index in range(len(frames) - 1):
            start = boot.keyframe_ms(frames[index]["at"], duration)
            end = boot.keyframe_ms(frames[index + 1]["at"], duration)
            first = boot.snap(frames[index][key] * unit)
            second = boot.snap(frames[index + 1][key] * unit)
            inside = [s for s in samples if start <= s["ms"] <= end]
            low, high = min(first, second), max(first, second)
            expect(
                f"{column} stays within {first}..{second}"
                f" from {start} to {end} ms",
                all(low <= s[column] <= high for s in inside),
            )
            values = [s[column] for s in inside]
            ordered = sorted(values, reverse=second < first)
            expect(
                f"{column} is monotone from {start} to {end} ms",
                values == ordered,
            )
        for frame in frames:
            at_ms = boot.keyframe_ms(frame["at"], duration)
            if at_ms % boot.SAMPLE_MS == 0:
                expect(
                    f"{column} at {at_ms} ms is the keyframe's {frame[key]}"
                    f" exactly",
                    samples[at_ms // boot.SAMPLE_MS][column]
                    == boot.snap(frame[key] * unit),
                )

    fade_end = -(-art["fade"]["duration_ms"] // boot.SAMPLE_MS)
    expect(
        f"the opacity is 255 from sample {fade_end}",
        all(s["fade"] == boot.BYTE_MAX for s in samples[fade_end:])
        and all(a["fade"] <= b["fade"] for a, b in zip(samples, samples[1:])),
    )
    appear = art["shadow"]["keyframes"][1]
    still = boot.keyframe_ms(appear["at"], art["shadow"]["duration_ms"])
    still_sample = still // boot.SAMPLE_MS
    expect(
        f"the shadow is 0 through sample {still_sample} and not after",
        all(s["shadow_opacity"] == 0 for s in samples[: still_sample + 1])
        and samples[still_sample + 1]["shadow_opacity"] > 0,
    )
    delay = art["wordmark"]["delay_ms"] // boot.SAMPLE_MS
    expect(
        f"the wordmark is 0 through sample {delay} and 255 at the end",
        all(s["wordmark"] == 0 for s in samples[: delay + 1])
        and samples[delay + 1]["wordmark"] > 0
        and last["wordmark"] == boot.BYTE_MAX,
    )

    tip = boot.quill_tip(art)
    heights = [boot.place_point(art, tip, s)[1] for s in samples[: base + 1]]
    turn = boot.keyframe_ms(
        art["y"]["keyframes"][2]["at"], art["y"]["duration_ms"]
    )
    turn_sample = -(-turn // boot.SAMPLE_MS)
    expect(
        "the quill tip never goes back up after 50% of the fall",
        all(
            a <= b
            for a, b in zip(heights[turn_sample:], heights[turn_sample + 1 :])
        ),
    )
    expect(
        "the quill tip is lowest at the end, and only there",
        all(h < heights[base] for h in heights[:base]),
    )
    return problems


def check_boot_source() -> list[str]:
    """I1: the generator may call no libm function."""
    tree = ast.parse(BOOT_SOURCE.read_text(encoding="utf-8"))
    problems = []
    for node in ast.walk(tree):
        if isinstance(node, ast.Pow):
            problems.append("boot.py uses ** (host libm)")
        elif isinstance(node, ast.Import):
            for alias in node.names:
                if alias.name == "math":
                    problems.append("boot.py imports math whole")
        elif isinstance(node, ast.ImportFrom) and node.module == "math":
            for alias in node.names:
                if alias.name not in ("floor", "sqrt"):
                    problems.append(f"boot.py imports math.{alias.name}")
        elif isinstance(node, ast.Attribute) and isinstance(
            node.value, ast.Name
        ):
            if node.value.id == "math":
                problems.append(f"boot.py calls math.{node.attr}")
    for angle in range(0, 65 * 64):
        degrees = angle / 64
        sine, cosine = boot.sine_cosine(degrees)
        radians = degrees * math.pi / 180
        if (
            abs(sine - math.sin(radians)) > 1e-15
            or abs(cosine - math.cos(radians)) > 1e-15
        ):
            problems.append(f"boot.py's sine or cosine is off at {degrees}")
            break
    return problems


FRAME_FILE_HEADER = ROOT / "src" / "user" / "boot_picture" / "frame_file.h"


def check_frame_file_column(art: dict) -> list[str]:
    """The column's numbers of frame_file.h (which the parser's mask and
    frame rules use) are boot.json's."""
    header = FRAME_FILE_HEADER.read_text(encoding="utf-8")
    shadow = art["shadow"]
    wanted = {
        "BoxSize": art["feather"]["size"],
        "ColumnGap": art["column"]["gap"],
        "WordmarkLine": art["wordmark"]["line_height"],
        "TrackHeight": art["track"]["height"],
        "StageLine": art["stage_line"]["min_height"],
        "ShadowX": shadow["left"],
        "ShadowY": shadow["top"],
        "ShadowWidth": shadow["width"],
        "ShadowHeight": shadow["height"],
    }
    problems = []
    for name, value in wanted.items():
        match = re.search(
            rf"constexpr u?int(?:16|32)_t {name} = (\d+);", header
        )
        if match is None:
            problems.append(f"frame_file.h has no constant {name}")
        elif int(match.group(1)) != value:
            problems.append(
                f"frame_file.h {name} is {match.group(1)}, boot.json says"
                f" {value}"
            )
    return problems


def check_boot(text: str) -> list[str]:
    try:
        parsed = parse_boot_prototype(text)
    except (PrototypeError, AttributeError, KeyError, ValueError) as error:
        return [
            f"boot art: the prototype's boot() is not understood: {error!r}"
        ]
    art = json.loads((ART / "boot.json").read_text(encoding="utf-8"))
    problems = differences(art, parsed, "boot.json")
    if problems:
        return problems
    try:
        samples = boot.make_samples(art)
        problems += check_boot_reference(parsed, samples)
        committed = boot.SAMPLES_FILE.read_text(encoding="utf-8")
        if committed != boot.render_samples(samples):
            problems.append(
                "boot_samples.txt is not what boot.py generates from boot.json"
            )
        else:
            problems += check_boot_pins(art, boot.parse_samples(committed))
        problems += check_boot_source()
        problems += check_frame_file_column(art)
    except (boot.ArtError, OSError, ValueError) as error:
        problems.append(f"boot samples: {error}")
    return problems


def main() -> int:
    mode = sys.argv[1] if len(sys.argv) == 2 else ""
    if mode == "files":
        problems = check_files()
        summary = "art files ok: checksums, parse, every name exists"
    elif mode == "prototype":
        problems = check_prototype()
        summary = (
            "art ok: the art sources and boot samples equal the prototype"
        )
    else:
        print(__doc__)
        return 2
    for problem in problems:
        print(f"FAIL {problem}")
    if problems:
        return 1
    print(summary)
    return 0


if __name__ == "__main__":
    sys.exit(main())
