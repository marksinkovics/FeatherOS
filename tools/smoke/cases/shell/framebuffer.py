from smoke.cases.shell.part import Part

# fbtest takes console 1's screen for its checks, which it gives back each
# time; the pty run is a program on a pseudo-terminal, which has no screen.
# fbdemo's pattern is checked by GRAPHICS_TEST; here only its help and the
# same refusal; fontview and uicard likewise (PIXELS_TEST draws uicard's
# pages); elements needs the compositor, so only its help and a bad option.
FRAMEBUFFER_INPUT = (
    b"fbtest\n",
    b'script -q -c "fbtest pty" /tmp/fbpty.txt\n',
    b"fbdemo -h\n",
    b'script -q -c "fbdemo 1" /tmp/fbdemo.txt\n',
    b"fbbench -h\n",
    b"fbbench --quick\n",
    b"fontview -h\n",
    b'script -q -c "fontview --card" /tmp/fontview.txt\n',
    b"uicard -h\n",
    b"uicard --page 9\n",
    b'script -q -c "uicard" /tmp/uicard.txt\n',
    b"elements -h\n",
    b"elements --bogus\n",
    b"echo after fbtest | upper\n",
)
EXPECTED_FRAMEBUFFER_OUTPUT = (
    "fbtest: ok",
    "fbtest pty: ok",
    "Takes the screen of the console it runs on",
    "fbdemo: FB_ACQUIRE: Not a terminal",
    "Takes the screen of the console it runs on and times FB_PRESENT",
    "fbbench: 1024x768 3 presents",
    "fbbench: 640x480 3 presents",
    "fbbench: 32x32 3 presents",
    "fbbench: done",
    "fontview [name] shows the glyph table",
    "fontview: FB_ACQUIRE: Not a terminal",
    "draws page N (1 to 4, default 1) of the",
    "usage: uicard [--page N] [--theme id] [--accent id]",
    "uicard: FB_ACQUIRE: Not a terminal",
    "then ends. The window closing ends the program.",
    "usage: elements [--still] [--log]",
    "\nAFTER FBTEST",
)

PART = Part(FRAMEBUFFER_INPUT, EXPECTED_FRAMEBUFFER_OUTPUT)
