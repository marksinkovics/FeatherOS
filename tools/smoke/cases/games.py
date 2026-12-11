"""The games in a window under `desktop` (M44 F1c, T48): the oracles of
GRAPHICS_TEST and DUNGEON_TEST on a full-screen window. The game covers the
whole 1024x768 output, so the console's pixel positions hold unchanged."""

import os
import re
import shutil
import time
from pathlib import Path

from smoke.cases import dungeon, graphics
from smoke.cases.screen import RETRY_SECONDS, Found

ON = ("ON", "1")
CALCULATOR = "Calculator"
GAME_SEED = 7
GAME_START_SECONDS = 14.0
REDRAW_SECONDS = 6.0
# Twenty presents through the compositor, one per key.
WALK_SECONDS = 45.0
WALK_PAUSE_SECONDS = 0.15
GAMES_TIMEOUT_SECONDS = 700
FEATHERFALL = "featherfall"
WICKDEEP = "wickdeep"
REGISTRY = {
    FEATHERFALL: f"/system/featherfall --seed {GAME_SEED}",
    WICKDEEP: f"/system/wickdeep --seed {GAME_SEED}",
}


def EnvOn(name):
    return os.environ.get(name, "") in ON


def DesktopGames():
    """GAMES_DESKTOP=ON turns GRAPHICS_TEST and DUNGEON_TEST into this part
    for their own game; APPS_PART=games alone plays both."""
    if not EnvOn("GAMES_DESKTOP"):
        return None
    games = []
    if EnvOn("GRAPHICS_TEST"):
        games.append(FEATHERFALL)
    if EnvOn("DUNGEON_TEST"):
        games.append(WICKDEEP)
    return games or None


def PauseBox(pixels):
    return graphics.ExpectColor(
        pixels,
        "the pause box",
        (graphics.WELL_X + 8, graphics.WELL_Y + 8),
        graphics.OVERLAY_FILL,
    )


def FrameOrPause(pixels):
    if PauseBox(pixels) is None:
        return None
    return graphics.ExpectFrame(pixels)


class GamesPart:
    """Mixed into Apps."""

    def GamesList(self):
        return DesktopGames() or [WICKDEEP, FEATHERFALL]

    def GamesStarted(self):
        # The games start last so that the last one has the focus when it
        # asks for the screen; the Calculator is the window to switch to.
        return ",".join(["calculator"] + self.GamesList()[::-1])

    def GamesMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = [
            "mkdir /tmp/apps",
            "echo name=Calculator > /tmp/apps/calculator.app",
            "echo command=/system/calculator >> /tmp/apps/calculator.app",
        ]
        for name in self.GamesList():
            lines += [
                f"echo name={name} > /tmp/apps/{name}.app",
                f"echo command={REGISTRY[name]} >> /tmp/apps/{name}.app",
                f'echo "flags=single full-screen" >> /tmp/apps/{name}.app',
            ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        titles = [CALCULATOR] + self.GamesList()
        yield from self.Until(
            mark,
            "the Calculator and the games' windows",
            lambda scene: all(
                self.Frame(scene, title) is not None for title in titles
            ),
        )
        for name in self.GamesList():
            if name == FEATHERFALL:
                yield from self.PlayFeatherfall()
            else:
                yield from self.PlayWickdeep()
            if self.failure is not None:
                return

    def Expect(self, what, check, seconds=RETRY_SECONDS):
        failure = self.Dump(check, seconds)
        self.Keep(what if failure is None else f"FAILED {what}")
        if failure is not None and self.failure is None:
            self.failure = f"{what}: {failure}"
        return failure is None

    def Keep(self, what):
        folder = Path(self.args.build_dir).parent / "pictures" / "games"
        folder.mkdir(parents=True, exist_ok=True)
        name = re.sub(r"[^a-z0-9]+", "_", what.lower()).strip("_")
        try:
            shutil.copyfile(
                self.dump_path,
                folder / f"{Path(self.args.build_dir).name}_{name}.ppm",
            )
        except OSError:
            pass

    def AwayAndBack(self, name, what, check):
        """Super+Tab to the Calculator, which must show the desktop and not
        the game, and Super+Tab back: the game redraws as it was."""
        yield from self.Raise(CALCULATOR)
        if self.Probe(check):
            self.failure = f"{name} is still on the screen with the Calculator"
            return
        yield from self.Raise(name)
        self.Expect(what, check, REDRAW_SECONDS)

    def Closed(self, name, why):
        mark = len(self.out)
        yield from self.Until(
            mark,
            f"{name} closed by {why}",
            lambda scene: self.Frame(scene, name) is None,
        )

    def PlayFeatherfall(self):
        name = FEATHERFALL
        yield from self.Raise(name)
        if not self.Expect(
            "featherfall's frame", FrameOrPause, GAME_START_SECONDS
        ):
            return
        # A window that lost the focus has paused the game (Hidden).
        if self.Probe(PauseBox):
            self.Tap("p")
            time.sleep(0.5)
        if not self.Expect(
            "featherfall's well", graphics.ExpectEmptyWell, GAME_START_SECONDS
        ):
            return
        self.Chord(("left", True))
        time.sleep(0.8)
        self.Chord(("left", False))
        self.Tap("spc")
        if not self.Expect(
            "a piece at the left wall", graphics.ExpectLockedPiece
        ):
            return
        self.Tap("p")
        if not self.Expect("the pause box", graphics.ExpectPaused):
            return
        yield from self.AwayAndBack(
            name, "the pause box after Super+Tab", graphics.ExpectPaused
        )
        if self.failure is not None:
            return
        self.Tap("p")
        if not self.Expect("after resuming", graphics.ExpectLockedPiece):
            return
        for _ in range(graphics.HARD_DROP_ROUNDS):
            for _ in range(graphics.HARD_DROPS_PER_ROUND):
                self.Tap("spc")
            time.sleep(0.3)
            if self.Probe(graphics.ExpectEntry):
                break
        if not self.Expect("the game-over screen", graphics.ExpectEntry):
            return
        time.sleep(graphics.INITIALS_GUARD_SECONDS)
        for key in ("a", "b", "c"):
            self.Tap(key)
        if not self.Expect("the initials", graphics.ExpectInitials):
            return
        self.Tap("ret")
        if not self.Expect("the high score table", graphics.ExpectTable):
            return
        self.Tap("esc")
        yield from self.Closed(name, "Esc")

    def FirstFloor(self, pixels):
        failure = dungeon.ExpectFrame(pixels)
        if failure is None and not Found(
            pixels,
            dungeon.FLOOR_X,
            dungeon.FLOOR_Y,
            dungeon.FLOOR_WIDTH,
            dungeon.FLOOR_HEIGHT,
            dungeon.GLOW,
        ):
            failure = "the wick-keeper's glow is not on the floor"
        if failure is None:
            self.first_floor = dungeon.FloorBytes(pixels)
        return failure

    def FloorIs(self, which):
        def check(pixels):
            failure = dungeon.ExpectFrame(pixels)
            if failure is None and dungeon.FloorBytes(pixels) != which():
                failure = "the floor is not the one it was"
            return failure

        return check

    def Walked(self, pixels):
        if dungeon.ExpectBox(pixels) is None:
            return "the pack is still open"
        floor = dungeon.FloorBytes(pixels)
        if floor == self.first_floor:
            return "the floor did not change after 20 arrow presses"
        self.last_floor = floor
        return None

    def PlayWickdeep(self):
        name = WICKDEEP
        self.first_floor = None
        self.last_floor = None
        yield from self.Raise(name)
        if not self.Expect(
            "wickdeep's first floor", self.FirstFloor, GAME_START_SECONDS
        ):
            return
        first = self.FloorIs(lambda: self.first_floor)
        self.Tap("i")
        if not self.Expect(
            "the pack", lambda pixels: dungeon.ExpectBox(pixels, "PACK")
        ):
            return
        self.Tap("esc")
        if not self.Expect("after closing the pack", first):
            return
        self.Tap("h")
        if not self.Expect(
            "the help", lambda pixels: dungeon.ExpectBox(pixels, "WICKDEEP")
        ):
            return
        self.Tap("spc")
        if not self.Expect("after closing the help", first):
            return
        for key in dungeon.WALK:
            self.Tap(key)
            time.sleep(WALK_PAUSE_SECONDS)
        time.sleep(2)
        self.Tap("i")
        if not self.Expect(
            "the pack after the walk",
            lambda pixels: dungeon.ExpectBox(pixels, "PACK"),
            WALK_SECONDS,
        ):
            return
        self.Tap("esc")
        if not self.Expect(
            "after 20 arrow presses", self.Walked, WALK_SECONDS
        ):
            return
        yield from self.AwayAndBack(
            name,
            "the floor after Super+Tab",
            self.FloorIs(lambda: self.last_floor),
        )
        if self.failure is not None:
            return
        self.Tap("esc")
        yield from self.Closed(name, "Esc")
