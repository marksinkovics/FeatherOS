#!/usr/bin/env python3
"""Evaluates the boot splash's animation (docs/design/M38.md 1.2): the
prototype's keyframes from tools/gui/art/boot.json, sampled every 20 ms, and
the feather's rotated outlines per frame.

boot.py          write tools/gui/boot_samples.txt
boot.py --check  compare it with what the art produces, change nothing
boot.py --outlines FILE
                 also write the frames' outlines as a temporary FVOL file
                 (the input of guirender boot-frames)
boot.py --guirender PATH
                 also write initramfs/gui/boot.ffbp, the frame file
                 (src/user/boot_picture/frame_file.h), and its line of
                 initramfs/gui/SHA256SUMS: the outlines go through the built
                 guirender's boot-frames. With --check, compare those too.

Every host must write the same bytes (invariant I1), so the script uses only
+ - * / and sqrt on doubles, rounds with floor(x + 1/2), and iterates lists in
file order. The sine and cosine are a fixed-length Taylor series, the
cubic-bezier's progress 60 bisection steps; no libm function is called.

The animation is the prototype's `boot()` and its CSS. A keyframe's
animation-timing-function eases the segment that starts at that keyframe, and
an animation's own easing applies to every segment with none of its own.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
import tempfile
from math import floor
from pathlib import Path

import fvol
import outlines
import sums

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
ART = HERE / "art"
BOOT_ART = ART / "boot.json"
SAMPLES_FILE = HERE / "boot_samples.txt"
GUI_DIR = ROOT / "initramfs" / "gui"
FRAMES_FILE = GUI_DIR / "boot.ffbp"
SUMS_FILE = GUI_DIR / "SHA256SUMS"
SYSTEM_DIR = ROOT / "initramfs"

SAMPLE_MS = 20
OFFSET_UNIT = 256
ANGLE_UNIT = 65536
FRACTION_UNIT = 65536
BYTE_MAX = 255
BISECTION_STEPS = 60
TAYLOR_TERMS = 12
PI = 3.141592653589793
STRAIGHT_ANGLE = 180.0

# The shared box of every frame's drawings (design 1.2): the feather's box has
# its corner at (128, 160) of a 320x288 px view box, which holds the feather
# at every pose (relative to the box it reaches x -94..144, y -122..96).
VIEW_WIDTH = 320
VIEW_HEIGHT = 288
CORNER_X = 128
CORNER_Y = 160

# CSS Easing Functions Level 1: the keywords the prototype uses.
KEYWORD_EASINGS = {
    "ease": (0.25, 0.1, 0.25, 1.0),
    "ease-in": (0.42, 0.0, 1.0, 1.0),
    "linear": None,
}
BEZIER = re.compile(r"cubic-bezier\(([^,()]+),([^,()]+),([^,()]+),([^,()]+)\)")

VANE_PREFIX = "vane."
BARB_PREFIX = "barb."
SHAFT_PREFIX = "shaft."
SHADOW_PREFIX = "shadow."


class ArtError(Exception):
    pass


def snap(value: float) -> int:
    return floor(value + 0.5)


def parse_easing(text: str):
    """None for linear, else the bezier's (x1, y1, x2, y2); the x values must
    be in 0..1 or the curve's x is not monotone and bisection is wrong."""
    text = text.replace(" ", "")
    if text in KEYWORD_EASINGS:
        return KEYWORD_EASINGS[text]
    match = BEZIER.fullmatch(text)
    if match is None:
        raise ArtError(f"easing {text!r} is not one the script knows")
    x1, y1, x2, y2 = (float(group) for group in match.groups())
    if not (0.0 <= x1 <= 1.0 and 0.0 <= x2 <= 1.0):
        raise ArtError(f"easing {text!r} has an x outside 0..1")
    return (x1, y1, x2, y2)


def bezier_axis(s: float, first: float, second: float) -> float:
    u = 1.0 - s
    return 3.0 * u * u * s * first + 3.0 * u * s * s * second + s * s * s


def eased(easing, progress: float) -> float:
    """The eased progress of a 0..1 `progress`; the ends are exact."""
    if progress <= 0.0:
        return 0.0
    if progress >= 1.0:
        return 1.0
    if easing is None:
        return progress
    x1, y1, x2, y2 = easing
    low = 0.0
    high = 1.0
    for _ in range(BISECTION_STEPS):
        middle = (low + high) / 2.0
        if bezier_axis(middle, x1, x2) < progress:
            low = middle
        else:
            high = middle
    return bezier_axis((low + high) / 2.0, y1, y2)


def keyframe_ms(at: int, duration_ms: int) -> int:
    if (at * duration_ms) % 100 != 0:
        raise ArtError(f"{at}% of {duration_ms} ms is not a whole millisecond")
    return at * duration_ms // 100


def span_value(
    easing, start_ms: int, end_ms: int, first, second, t_ms: int
) -> float:
    return first + (second - first) * eased(
        easing, (t_ms - start_ms) / (end_ms - start_ms)
    )


def keyframed(animation: dict, key: str, t_ms: int) -> float:
    """The value of `key` at `t_ms` of an animation with `fill: both`."""
    frames = animation["keyframes"]
    duration = animation["duration_ms"]
    if t_ms >= duration:
        return frames[-1][key]
    for index in range(len(frames) - 1):
        start = keyframe_ms(frames[index]["at"], duration)
        end = keyframe_ms(frames[index + 1]["at"], duration)
        if start <= t_ms < end:
            easing = parse_easing(
                frames[index].get("easing", animation["easing"])
            )
            return span_value(
                easing,
                start,
                end,
                frames[index][key],
                frames[index + 1][key],
                t_ms,
            )
    return frames[0][key]


def faded(animation: dict, t_ms: int, delay_ms: int) -> float:
    """A from/to animation: the `from` value before its delay, the `to`
    value after its end."""
    start = delay_ms
    end = delay_ms + animation["duration_ms"]
    if t_ms <= start:
        return animation["from"]
    if t_ms >= end:
        return animation["to"]
    return span_value(
        parse_easing(animation["easing"]),
        start,
        end,
        animation["from"],
        animation["to"],
        t_ms,
    )


def sine_cosine(degrees: float) -> tuple[float, float]:
    angle = degrees * PI / STRAIGHT_ANGLE
    square = angle * angle
    sine = angle
    cosine = 1.0
    sine_term = angle
    cosine_term = 1.0
    for n in range(1, TAYLOR_TERMS + 1):
        cosine_term = -cosine_term * square / ((2 * n - 1) * (2 * n))
        sine_term = -sine_term * square / ((2 * n) * (2 * n + 1))
        cosine += cosine_term
        sine += sine_term
    return sine, cosine


def load_art() -> dict:
    return json.loads(BOOT_ART.read_text(encoding="utf-8"))


def end_ms(art: dict) -> int:
    """The last instant anything moves: the wordmark's fade ends at 2300 ms,
    the 2.1 s animations 200 ms before."""
    wordmark = art["wordmark"]
    return max(
        art["x"]["duration_ms"],
        art["y"]["duration_ms"],
        art["angle"]["duration_ms"],
        art["shadow"]["duration_ms"],
        art["fade"]["duration_ms"],
        wordmark["delay_ms"] + wordmark["duration_ms"],
    )


def base_ms(art: dict) -> int:
    """When the feather is at rest: the end of its three motions."""
    return max(
        art["x"]["duration_ms"],
        art["y"]["duration_ms"],
        art["angle"]["duration_ms"],
    )


def sample_count(art: dict) -> int:
    """Samples 0 and end_ms // 20 both exist: the animation's first and last
    instants."""
    return end_ms(art) // SAMPLE_MS + 1


def frame_count(art: dict) -> int:
    """The frames that differ: samples 0 to base_ms // 20; later samples show
    the last frame again."""
    return base_ms(art) // SAMPLE_MS + 1


def make_sample(art: dict, index: int) -> dict:
    t_ms = index * SAMPLE_MS
    wordmark = art["wordmark"]
    return {
        "index": index,
        "ms": t_ms,
        "x": snap(keyframed(art["x"], "value", t_ms) * OFFSET_UNIT),
        "y": snap(keyframed(art["y"], "value", t_ms) * OFFSET_UNIT),
        "angle": snap(keyframed(art["angle"], "value", t_ms) * ANGLE_UNIT),
        "fade": snap(faded(art["fade"], t_ms, 0) * BYTE_MAX),
        "shadow_opacity": snap(
            keyframed(art["shadow"], "opacity", t_ms) * FRACTION_UNIT
        ),
        "shadow_scale": snap(
            keyframed(art["shadow"], "scale", t_ms) * FRACTION_UNIT
        ),
        "wordmark": snap(
            faded(wordmark, t_ms, wordmark["delay_ms"]) * BYTE_MAX
        ),
    }


def make_samples(art: dict) -> list[dict]:
    return [make_sample(art, index) for index in range(sample_count(art))]


def first_shadow_sample(samples: list[dict]) -> int:
    for sample in samples:
        if sample["shadow_opacity"] > 0:
            return sample["index"]
    raise ArtError("the shadow never appears")


COLUMNS = (
    "ms",
    "x",
    "y",
    "angle",
    "fade",
    "shadow_opacity",
    "shadow_scale",
    "wordmark",
)

SAMPLES_HEADER = (
    "# Generated by tools/gui/boot.py from tools/gui/art/boot.json.\n"
    "# The boot splash's animation every 20 ms (docs/design/M38.md 1.2).\n"
    "# x, y: the feather's offset in 1/256 px.\n"
    "# angle: clockwise, in 1/65536 degree.\n"
    "# fade, wordmark: opacity 0..255; shadow_*: 1/65536.\n"
    "# sample " + " ".join(COLUMNS) + "\n"
)


def render_samples(samples: list[dict]) -> str:
    lines = [SAMPLES_HEADER]
    for sample in samples:
        fields = [str(sample["index"])] + [
            str(sample[name]) for name in COLUMNS
        ]
        lines.append(" ".join(fields) + "\n")
    return "".join(lines)


def parse_samples(text: str) -> list[dict]:
    samples = []
    for line in text.splitlines():
        if line.startswith("#") or not line.strip():
            continue
        numbers = [int(field) for field in line.split()]
        if len(numbers) != len(COLUMNS) + 1:
            raise ArtError(f"a samples line has {len(numbers)} fields")
        samples.append(dict(zip(("index",) + COLUMNS, numbers)))
    return samples


def svg_subpaths(art: dict) -> dict:
    """The feather's three drawings, flattened in the view box's units."""
    feather = art["feather"]
    tolerance = feather["view_box"] / outlines.FLATNESS_DIVISOR
    return {
        "vane": outlines.parse_path(feather["vane"], tolerance),
        "barbs": outlines.parse_path(feather["barbs"]["path"], tolerance),
        "shaft": outlines.parse_path(feather["shaft"]["path"], tolerance),
    }


def quill_tip(art: dict) -> tuple[float, float]:
    """The shaft's first point, the quill's lower end, in view box units."""
    subpaths = outlines.parse_path(
        art["feather"]["shaft"]["path"],
        art["feather"]["view_box"] / outlines.FLATNESS_DIVISOR,
    )
    return subpaths[0][0][0]


def place_point(art: dict, point, sample: dict) -> tuple[float, float]:
    """A point of the view box -> the feather box's pixels: scale, rotate
    clockwise about the transform origin, add the offsets (`.bdrop` x,
    `.bfeather` y; `.brot` is the rotation)."""
    feather = art["feather"]
    scale = feather["size"] / feather["view_box"]
    centre_x = feather["size"] * feather["origin_x_percent"] / 100
    centre_y = feather["size"] * feather["origin_y_percent"] / 100
    sine, cosine = sine_cosine(sample["angle"] / ANGLE_UNIT)
    delta_x = point[0] * scale - centre_x
    delta_y = point[1] * scale - centre_y
    return (
        centre_x
        + delta_x * cosine
        - delta_y * sine
        + sample["x"] / OFFSET_UNIT,
        centre_y
        + delta_x * sine
        + delta_y * cosine
        + sample["y"] / OFFSET_UNIT,
    )


def placed_subpaths(art: dict, subpaths, sample: dict):
    out = []
    for points, closed in subpaths:
        moved = []
        for point in points:
            x, y = place_point(art, point, sample)
            moved.append((x + CORNER_X, y + CORNER_Y))
        out.append((moved, closed))
    return out


def scaled_width(art: dict, width: float) -> int:
    feather = art["feather"]
    return snap(width * (feather["size"] / feather["view_box"]) * OFFSET_UNIT)


def ellipse_subpaths(art: dict, sample: dict):
    shadow = art["shadow"]
    scale = sample["shadow_scale"] / FRACTION_UNIT
    radius_x = shadow["width"] / 2 * scale
    radius_y = shadow["height"] / 2
    centre_x = CORNER_X + shadow["left"] + shadow["width"] / 2
    centre_y = CORNER_Y + shadow["top"] + radius_y
    left = (centre_x - radius_x, centre_y)
    right = (centre_x + radius_x, centre_y)
    tolerance = art["feather"]["size"] / outlines.FLATNESS_DIVISOR
    points = [left]
    points += outlines.flatten_arc(
        left, radius_x, radius_y, 0.0, 1, 1, right, tolerance
    )
    points += outlines.flatten_arc(
        right, radius_x, radius_y, 0.0, 1, 1, left, tolerance
    )
    return [(points, True)]


def check_inside(drawing: fvol.Drawing) -> None:
    for item in drawing.items:
        for polyline in item.polylines:
            for x, y in polyline.points:
                if not (
                    0 <= x <= VIEW_WIDTH * OFFSET_UNIT
                    and 0 <= y <= VIEW_HEIGHT * OFFSET_UNIT
                ):
                    raise ArtError(f"{drawing.name} leaves the view box")


def frame_drawings(art: dict, samples: list[dict]) -> list[fvol.Drawing]:
    """vane.NNN, barb.NNN and shaft.NNN for every frame, shadow.NN for every
    sample from the first one with a shadow to the last frame."""
    shapes = svg_subpaths(art)
    drawings = []
    for index in range(frame_count(art)):
        sample = samples[index]
        for prefix, shape, stroke, width in (
            (VANE_PREFIX, "vane", False, 0),
            (
                BARB_PREFIX,
                "barbs",
                True,
                scaled_width(art, art["feather"]["barbs"]["width"]),
            ),
            (
                SHAFT_PREFIX,
                "shaft",
                True,
                scaled_width(art, art["feather"]["shaft"]["width"]),
            ),
        ):
            item = fvol.Item(
                stroke,
                width=width,
                polylines=outlines.to_polylines(
                    placed_subpaths(art, shapes[shape], sample), stroke
                ),
            )
            drawings.append(
                fvol.Drawing(
                    f"{prefix}{index:03d}", VIEW_WIDTH, VIEW_HEIGHT, [item]
                )
            )
    first = first_shadow_sample(samples)
    for index in range(first, frame_count(art)):
        item = fvol.Item(
            False,
            polylines=outlines.to_polylines(
                ellipse_subpaths(art, samples[index]), False
            ),
        )
        drawings.append(
            fvol.Drawing(
                f"{SHADOW_PREFIX}{index - first:02d}",
                VIEW_WIDTH,
                VIEW_HEIGHT,
                [item],
            )
        )
    for drawing in drawings:
        check_inside(drawing)
    return drawings


def outlines_blob(art: dict, samples: list[dict]) -> bytes:
    return fvol.write(frame_drawings(art, samples))


def text_lines(art: dict) -> list[str]:
    """The wordmark, then the four stage lines the frame file holds."""
    stages = [stage["text"] for stage in art["stages"] if stage["text"]]
    if len(stages) != 4:
        raise ArtError(
            f"the frame file has four stage lines, not {len(stages)}"
        )
    return [art["wordmark"]["text"]] + stages


def frame_file(art: dict, samples: list[dict], guirender: Path) -> bytes:
    """What guirender boot-frames makes of the frames' outlines and the
    samples, which it takes from here and not from the committed file."""
    with tempfile.TemporaryDirectory() as folder:
        outlines_path = Path(folder) / "outlines.fvol"
        samples_path = Path(folder) / "samples.txt"
        out_path = Path(folder) / "boot.ffbp"
        outlines_path.write_bytes(outlines_blob(art, samples))
        samples_path.write_text(render_samples(samples), encoding="utf-8")
        command = [
            str(guirender),
            "boot-frames",
            "--outlines",
            str(outlines_path),
            "--samples",
            str(samples_path),
            "--system",
            str(SYSTEM_DIR),
            "--out",
            str(out_path),
        ]
        for text in text_lines(art):
            command += ["--line", text]
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode != 0:
            raise ArtError(
                f"guirender boot-frames failed: {result.stderr.strip()}"
            )
        return out_path.read_bytes()


def outputs(
    art: dict, samples: list[dict], frames: bytes | None = None
) -> dict[Path, bytes]:
    files = {SAMPLES_FILE: render_samples(samples).encode("utf-8")}
    if frames is not None:
        existing = SUMS_FILE.read_text("utf-8") if SUMS_FILE.exists() else ""
        listed = sums.merged(
            existing, FRAMES_FILE.name, hashlib.sha256(frames).hexdigest()
        )
        files[FRAMES_FILE] = frames
        files[SUMS_FILE] = listed.encode("utf-8")
    return files


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument(
        "--check", action="store_true", help="compare, change nothing"
    )
    parser.add_argument(
        "--outlines",
        type=Path,
        help="write the frames' outlines (FVOL) to this file",
    )
    parser.add_argument(
        "--guirender",
        type=Path,
        help="the built guirender: also make the frame file",
    )
    args = parser.parse_args()
    if args.check and args.outlines:
        parser.error("--check changes no file")
    try:
        art = load_art()
        samples = make_samples(art)
        frames = (
            frame_file(art, samples, args.guirender)
            if args.guirender
            else None
        )
        files = outputs(art, samples, frames)
        blob = outlines_blob(art, samples) if args.outlines else b""
    except (ArtError, fvol.FvolError, KeyError, ValueError, OSError) as error:
        print(f"FAIL {error}")
        return 1
    stale = []
    for path, data in files.items():
        current = path.read_bytes() if path.exists() else None
        if current != data:
            stale.append(path)
            if not args.check:
                path.write_bytes(data)
    names = ", ".join(str(path.relative_to(ROOT)) for path in stale)
    if args.outlines:
        args.outlines.write_bytes(blob)
    if args.check:
        if stale:
            print(f"FAIL not what boot.py generates: {names}")
            return 1
        print(
            "boot ok: the samples and the frame file are what the art makes"
            if frames is not None
            else "boot ok: the samples are what the art generates"
        )
        return 0
    print(f"wrote {names}" if stale else "boot unchanged")
    return 0


if __name__ == "__main__":
    sys.exit(main())
