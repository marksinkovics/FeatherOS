import os
import re
import subprocess
import tempfile
import time
from pathlib import Path

import create_usb_disks as usb_disks
from create_test_disk import FAT16_START, ROOT_START

from smoke.cases.access import Segment, Step
from smoke.cases.compositor import BORDER, TITLE_BAR
from smoke.cases.games import GAMES_TIMEOUT_SECONDS, DesktopGames, GamesPart
from smoke.cases.screen import PixelAt
from smoke.cases.shell_ui import STARTED_SHELL, STATUS, ShellUi
from smoke.cases.sound import AMPLITUDE, MINIMUM_WINDOWS, Amplitude, ReadWav
from smoke.cases.sound import WINDOW as WAV_WINDOW
from smoke.cases.wm import SUPER_KEY
from smoke.disk_checks import (
    Debugfs,
    E2fsck,
    FindE2fsprogs,
    FsckFat,
    MtoolsSpec,
    Mtype,
    PartitionBytes,
)
from smoke.qemu import SendQmpCommand
from smoke.terminal import SHELL_PROMPT

POPUP_MAPPED = re.compile(
    rb"compositor: popup \d+ mapped (-?\d+) -?\d+ (\d+) \d+"
)
TYPED = "smoke test"
# The apps run as the person of a real session, not as root.
USER = "feather"
HOME = "/home/feather"
NOTES_FILE = f"{HOME}/notes.txt"
CALC_LOG = f"{HOME}/calc.log"
FILES_LOG = f"{HOME}/files.log"
FILES_SEED = f"{HOME}/hello.txt"
STICK_POINT = "/tmp/usb"
STICK_PLUG_SECONDS = 60
WINDOW_PROBE = (600, 540)
LIGHT_MINIMUM = 160
SETTLE_SECONDS = 8
SETTINGS_FILE = f"cat {HOME}/.config/desktop.conf"
KEPT = "keep"
TRASHED = "gone"
# Deleted with Shift+Delete and its question: in neither folder nor trash.
DELETED = "doomed"
# Files opens in the list view; cases that click or wait for icons pin the
# icon view through the person's Files preferences.
FILES_PREFERENCES = f"{HOME}/Library/files"
ICON_VIEW_SETUP = (
    f"mkdir {HOME}/Library",
    f"mkdir {FILES_PREFERENCES}",
    f"write {FILES_PREFERENCES}/preferences files.view=icons",
    f"chown 1000 {HOME}/Library",
    f"chown 1000 {FILES_PREFERENCES}",
    f"chown 1000 {FILES_PREFERENCES}/preferences",
)

# Calculator keys by pointer: the window's content is 250 x 340 under a
# border and a title bar; the display is about 40 px under the 12 px margin and
# the five rows of keys share what is left, each key centred in its row.
CALC_SIZE = (250, 340)
CALC_MARGIN = 12
CALC_DISPLAY = 40
CALC_COLUMNS = 4
CALC_ROWS = 5
CLICKED_ROWS = {"7": (1, 0), "8": (1, 1), "*": (1, 3), "=": (4, 3)}
KEYS_RESULT = "144"
CLICKS_RESULT = "56"

PARTS = (
    "terminal",
    "files",
    "settings",
    "settings-more",
    "settings-nav",
    "settings-display",
    "settings-mode-keep",
    "settings-mode-revert",
    "notes",
    "tasks",
    "tasks-admin",
    "settings-admin",
    "viewer",
    "viewer-jpeg",
    "files-usb",
    "files-drag",
    "portal",
    "portalnotes",
    "codefolder",
    "deliver",
    "filesnew",
    "fileslist",
    "portaldrop",
    "grants",
    "fullaccess",
    "sound",
    "together",
    "games",
)
TOGETHER_FLOOD_SECONDS = 10
WINDOW_INSET = 20

# T46: `uitest` with the Tester role drives the Task Manager. `busy` is a
# program of the person that counts primes for minutes, so it is the first
# row by CPU; the compositor's row belongs to root. The question's own End
# Task button shares its name with the window's, so Enter takes it (the
# dialog focuses it). A row shows up with no CPU reading, and the sampler
# reads once a second, so the first dump follows an advance past a sample:
# without it the dump can take the rows in their first order and their cells
# from the next reading.
SOUND_SCRIPT_PATH = "/tmp/sound.script"
SOUND_SCRIPT = (
    "wait ListItem Sound --timeout 600000",
    "do ListItem Sound Press",
    "wait Slider Volume Enabled --timeout 600000",
    "do Button 'Test sound' Press",
    "advance 3000",
)
# Settings' test tone and the one typed into Terminal.
SOUND_TONES = (660, 880)
TASKS_SCRIPT_PATH = "/tmp/t"
TASKS_BUSY = "/system/threads 1 1000000000"
TASKS_SCRIPT = (
    "wait Table Processes --timeout 600000",
    "wait Row threads --timeout 600000",
    "advance 1500",
    "dump",
    "do Row compositor Select",
    "advance 500",
    "dump",
    "do Row threads Select",
    "advance 500",
    "do Button 'End Task' Press",
    "wait Button Cancel --timeout 5000",
    "dump",
    "key Enter",
    "advance 3000",
    "dump",
    "advance 3000",
    "dump",
)
TASKS_LISTED, TASKS_ROOT, TASKS_ASKED, TASKS_ENDED = 4, 7, 12, 17

# B1: the Services tab's Stop and Start through the real administrator's
# dialog, the password typed by keys. The uitest clock is virtual and sudo
# runs in real time, so every wait is long.
TASKS_ADMIN_ROW = "tasks/Table:Services/Row:{}"
TASKS_ADMIN_SCRIPT = (
    "wait Table Processes --timeout 600000",
    "click Tab Services",
    f"wait {TASKS_ADMIN_ROW.format('dhcp')} --timeout 600000",
    f"do {TASKS_ADMIN_ROW.format('dhcp')} Select",
    "advance 500",
    "dump",
    "do Button Stop Press",
    "wait Button Cancel --timeout 5000",
    "dump",
    "key W R O N G Enter",
    "wait Button 'Try Again' --timeout 600000",
    "dump",
    "do Button OK Press",
    "advance 500",
    "do Button Stop Press",
    "wait Button Cancel --timeout 5000",
    "key F E A T H E R Enter",
    f"wait {TASKS_ADMIN_ROW.format('dhcp')}/Cell:Stopped --timeout 600000",
    "advance 3000",
    "dump",
    f"do {TASKS_ADMIN_ROW.format('httpd')} Select",
    "advance 500",
    "do Button Start Press",
    "wait Button Cancel --timeout 5000",
    "key F E A T H E R Enter",
    f"wait {TASKS_ADMIN_ROW.format('httpd')}/Cell:Running --timeout 600000",
    "advance 3000",
    "dump",
)
TASKS_ADMIN_RUNNING, TASKS_ADMIN_ASKED, TASKS_ADMIN_REFUSED = 6, 9, 12
TASKS_ADMIN_STOPPED, TASKS_ADMIN_STARTED = 20, 28

# D1: Settings' administrator rows through the real dialog, typed by keys, in
# two desktop sessions with the serial console checking between them. After
# Change Password the DNS dialog takes the new password; the second session
# changes it back.
SETTINGS_ADMIN_PASSWORD_KEYS = "F E A T H E R"
SETTINGS_ADMIN_DNS = "192.0.2.53"
SETTINGS_ADMIN_ZONE = "Asia/Kathmandu"
# The fixed clock of STATUS, 09:41 UTC, in that zone.
SETTINGS_ADMIN_BAR = 'Button "Mon 30 Nov  15:26"'
SETTINGS_ADMIN_PAGE = b"<h1>FeatherOS</h1>"
SETTINGS_ADMIN_TIMEOUT_SECONDS = 600


def SettingsOpen(query, pane, first=False):
    """Opens a pane through the root's search: the grid shows only what is
    in view, and the System group lies below it."""
    timeout = 600000 if first else 60000
    return (
        f"wait TextField Search --timeout {timeout}",
        f"do TextField Search SetText {query}",
        f"wait ListItem {pane} --timeout 60000",
        f"do ListItem {pane} Press",
    )


def SettingsAdminChange(current, new):
    return (
        "wait Button 'Change Password' Enabled --timeout 600000",
        "do Button 'Change Password' Press",
        "wait Button Cancel --timeout 5000",
        f"key {current} Enter {new} Enter {new} Enter",
        "advance 3000",
        "wait Button 'Change Password' Enabled --timeout 600000",
        "advance 3000",
        "dump",
    )


SETTINGS_ADMIN_NEW_KEYS = f"{SETTINGS_ADMIN_PASSWORD_KEYS} 2"
SETTINGS_ADMIN_SCRIPTS = (
    (
        "wait ListItem Sharing --timeout 600000",
        "do ListItem Sharing Press",
        "wait Switch 'Web server' Enabled --timeout 600000",
        "dump",
        "do Switch 'Web server' Toggle",
        "wait Button Cancel --timeout 5000",
        f"key {SETTINGS_ADMIN_PASSWORD_KEYS} Enter",
        "advance 3000",
        "wait Switch 'Web server' Enabled --timeout 600000",
        "advance 3000",
        "dump",
        "do Button 'Back to Settings' Press",
        *SettingsOpen("Users", "Users"),
        *SettingsAdminChange(
            SETTINGS_ADMIN_PASSWORD_KEYS, SETTINGS_ADMIN_NEW_KEYS
        ),
        "do Button 'Back to Settings' Press",
        *SettingsOpen("Network", "Network"),
        "wait TextField 'DNS server' Enabled --timeout 600000",
        f"do TextField 'DNS server' SetText {SETTINGS_ADMIN_DNS}",
        "advance 500",
        "do Button Apply Press",
        "wait Button Cancel --timeout 5000",
        f"key {SETTINGS_ADMIN_NEW_KEYS} Enter",
        "advance 3000",
        "wait TextField 'DNS server' Enabled --timeout 600000",
        "advance 3000",
        "dump",
    ),
    (
        *SettingsOpen("Users", "Users", first=True),
        *SettingsAdminChange(
            SETTINGS_ADMIN_NEW_KEYS, SETTINGS_ADMIN_PASSWORD_KEYS
        ),
    ),
    # Its own session, so no script outgrows the stage's limit.
    (
        *SettingsOpen("Date", "'Date & Time'", first=True),
        "wait TextField 'Search time zones' Enabled --timeout 600000",
        "do TextField 'Search time zones' SetText kathm",
        "wait Button Apply Enabled --timeout 60000",
        "advance 500",
        "do Button Apply Press",
        "wait Button Cancel --timeout 5000",
        f"key {SETTINGS_ADMIN_PASSWORD_KEYS} Enter",
        "advance 3000",
        "wait TextField 'Search time zones' Enabled --timeout 600000",
        # The shell's trash poll, which also reads the zone.
        "advance 6000",
        "advance 1000",
        "dump",
    ),
)
SETTINGS_ADMIN_SCRIPT_PATHS = ("/tmp/s", "/tmp/s2", "/tmp/s3")

# folder-grants.md D8: `portaltest` asks the portal for Full Disk Access. The
# dialog names the app; uitest can read it but neither its accessibility
# action nor its injected click or key reaches it, so the dialog stays and
# /etc/grants/1000 never names portaltest.
FULLACCESS_SCRIPT_PATH = "/tmp/fullaccess.script"
FULLACCESS_SCRIPT = (
    "wait Button 'Ask Full Access' --timeout 600000",
    "click Button 'Ask Full Access'",
    "wait Button Allow --window portal --timeout 60000",
    "dump --window portal",
    "do Button Allow Press --window portal",
    "click Button Allow --window portal",
    "key Enter",
    "wait Button Allow --window portal --timeout 5000",
)
(
    FULLACCESS_DUMP,
    FULLACCESS_ACTION,
    FULLACCESS_CLICK,
    FULLACCESS_KEY,
    FULLACCESS_STAYS,
) = range(4, 9)
FULLACCESS_SECONDS = 150

# T32: `portaltest`, a confined app, opens and saves through the portal's
# dialog, which `uitest` drives. The dialog hides ~/Library, and a save name
# with a slash starts the Name field empty. The first Write Back saves the
# document that was opened, the second the one that was named. The dialog
# opens below the app's window, so a click on the part of it the app does not
# cover raises it before the keys go to it. Time is held while uitest runs, so
# the app's 20 ms poll for the portal's answer moves only on an `advance`.
# docs/design/folder-grants.md: what a confined app gets of each path, with
# ~/Downloads by default, ~/Projects granted rw, ~/Linked (a link into
# ~/Library) granted r, and Full Disk Access read-only.
GRANTS_DIR = f"{HOME}/Library/grantprobe"
GRANTS_SECONDS = 25
GRANTS_PROBES = (
    ("r", f"{HOME}/Downloads/d.txt", "ok"),
    ("w", f"{HOME}/Downloads/new.txt", "EACCES"),
    ("r", f"{HOME}/Projects/p.txt", "ok"),
    ("w", f"{HOME}/Projects/new.txt", "ok"),
    ("r", f"{HOME}/Documents/x.txt", "ok"),
    ("w", f"{HOME}/Documents/y.txt", "EACCES"),
    ("r", f"{HOME}/Library/other/secret", "ENOENT"),
    ("l", f"{HOME}/Library", "ENOENT"),
    ("s", f"{HOME}/Library", "ok"),
    ("r", f"{HOME}/Projects/link/secret", "ENOENT"),
    ("r", f"{HOME}/Linked/secret", "ENOENT"),
    ("r", "/tmp/shared", "ENOENT"),
    ("r", "/etc/passwd", "ENOENT"),
    ("r", "/etc/grants/1000", "ENOENT"),
    ("w", f"{GRANTS_DIR}/tmp/t", "ok"),
)
PORTAL_SEED = f"{HOME}/open.txt"
PORTAL_SAVED = f"{HOME}/saved.txt"
PORTAL_SCRIPT_PATH = "/tmp/portal.script"
PORTAL_ITEM = "open.txt  (12 B)"
PORTAL_TEXT = "portal-saved"
PORTAL_SCRIPT_SECONDS = 150
PORTAL_SCRIPT = (
    "wait Button 'Choose Open' --timeout 600000",
    "do Button 'Choose Open' Press",
    "wait TextField Path --timeout 60000",
    f"do TextField Path SetText {HOME}/Library",
    "click 600 450",
    "click TextField Path",
    "key Enter",
    "wait Label 'That folder cannot be opened.' --timeout 30000",
    "dump",
    f"do TextField Path SetText {HOME}",
    "key Enter",
    f"wait ListItem '{PORTAL_ITEM}' --timeout 30000",
    f"do ListItem '{PORTAL_ITEM}' Select",
    "do Button Open Press",
    "wait Label 'open: open.txt 12' --timeout 30000",
    "dump",
    "do Button 'Write Back' Press",
    "wait Label 'save: open.txt done' --timeout 30000",
    "dump",
    "do Button 'Choose Save' Press",
    "wait TextField Name --timeout 60000",
    "dump",
    "do TextField Name SetText saved.txt",
    "do Button Save Press",
    # A press before the app has the answer is refused as Busy.
    "wait Label 'save as: saved.txt' --timeout 30000",
    "do Button 'Write Back' Press",
    "wait Label 'save: saved.txt done' --timeout 30000",
    "dump",
)
# G1 to G7 of docs/design/drag-and-drop.md 9: `dragtest --file` (trusted)
# drags one .txt file onto `portaltest --drop` (confined). The app gets the
# file from the portal, read-only and without its path; a second take of the
# same drop and a take of a drop never made are both refused.
PORTALDROP_SEED = f"{HOME}/drop.txt"
# Apps write nothing to the serial line; the confined app logs in its folder.
PORTALDROP_LOG = f"{HOME}/Library/portaltest/drop.log"
# The drop, then two takes the portal refuses, each within 2.5 s.
PORTALDROP_WAIT_SECONDS = 12
PORTALDROP_LINES = (
    b"portaltest: over: files 1",
    b"portaltest: drop: drop-seed read-only, 0 paths",
    b"portaltest: again: refused",
    b"portaltest: forge: refused",
)
PORTALDROP_SECONDS = 60

# S8-3: Notes, confined by its shipped entry, opens the same file through the
# portal, takes new text and saves it back through the grant.
# Code opened from the desktop session, as the owner starts it: the welcome
# card's Open Folder shows the folder chooser and Choose opens the folder.
CODEFOLDER_SCRIPT_PATH = "/tmp/codefolder.script"
CODEFOLDER_SCRIPT = (
    "wait Button 'Open Folder...' --window code --timeout 600000",
    "click Button 'Open Folder...' --window code",
    "wait Button Choose --window code --timeout 30000",
    "advance 300",
    "dump",
    "click Button Choose --window code",
    "advance 1500",
    "dump",
)
(CODEFOLDER_CHOOSER, CODEFOLDER_OPENED) = [
    number
    for number, line in enumerate(CODEFOLDER_SCRIPT, 1)
    if line.startswith("dump")
]
PORTALNOTES_SCRIPT_PATH = "/tmp/portalnotes.script"
PORTALNOTES_SCRIPT = (
    "wait Button Open --window notes --timeout 600000",
    "do Button Open Press --window notes",
    "wait TextField Path --timeout 60000",
    # The dialog opens unfocused below Notes (security-S8.md): a click on its
    # uncovered corner raises it before Enter, which would go to Notes.
    "click 690 620",
    "click TextField Path --window portal",
    f"do TextField Path SetText {HOME}",
    "key Enter",
    f"wait ListItem '{PORTAL_ITEM}' --timeout 30000",
    f"do ListItem '{PORTAL_ITEM}' Select",
    "do Button Open Press --window portal",
    "advance 1000",
    "dump --window notes",
    f"do TextArea Text SetText {PORTAL_TEXT} --window notes",
    "do Button Save Press --window notes",
    "advance 3000",
    "dump --window notes",
)
(PORTALNOTES_OPENED, PORTALNOTES_SAVED) = [
    number
    for number, line in enumerate(PORTALNOTES_SCRIPT, 1)
    if line.startswith("dump")
]
(PORTAL_REFUSED, PORTAL_OPENED, PORTAL_WRITTEN, PORTAL_NAMING, PORTAL_DONE) = [
    number for number, line in enumerate(PORTAL_SCRIPT, 1) if line == "dump"
]

# M51.2: documents opened from Files while Notes and Viewer already run go to
# the running process, which opens a second window: Notes through a portal
# grant, the Viewer by path.
DELIVER_SCRIPT_PATH = "/tmp/deliver.script"
DELIVER_TEXTS = ("deliver-first", "deliver-second")
DELIVER_PICTURE = "picture.png - 64 x 48"
DELIVER_SCRIPT = (
    "wait ListItem deliver-a.txt --timeout 600000",
    "click --double ListItem deliver-a.txt",
    "wait TextArea Text --window notes --timeout 120000",
    "advance 1000",
    "dump --window notes",
    "key Super+Tab",
    "advance 1000",
    "click --double ListItem deliver-b.txt",
    "advance 5000",
    "dump --window notes",
    "key Super+Tab",
    "advance 1000",
    "click --double ListItem picture.png",
    "wait Image picture.png --timeout 120000",
    "advance 1000",
    "key Super+Tab",
    "advance 1000",
    "click --double ListItem picture.png",
    "advance 5000",
    "dump --desktop",
)

DELIVER_DUMPS = [
    number
    for number, step in enumerate(DELIVER_SCRIPT, 1)
    if step == "dump --window notes"
]
DELIVER_FRESH_DUMP, DELIVER_NOTES_DUMP = DELIVER_DUMPS

# File > New Window opens a second Files window of the same process, not a
# second process and not only an activation of the first.
FILESNEW_SCRIPT_PATH = "/tmp/filesnew.script"
# Files is not told its view here: a Row is only in the list view, which Files
# must start in.
FILESNEW_SCRIPT = (
    "wait Row filesnew.txt --timeout 600000",
    "key Super+N",
    "advance 5000",
    "dump --desktop",
)

# View > as List through the bar's menu from the pinned icon view, a sort by
# Size from the list's column header, then View > Sort By > Name from the bar
# (a submenu's rows follow its header in the bar's menu). The bar item is
# clicked and its rows are chosen by key. The table shows the files by name,
# then by size, then by name again; the names sort the other way round from
# the sizes.
FILESLIST_SCRIPT_PATH = "/tmp/fileslist.script"
FILESLIST_FILES = (("a-big.txt", "x" * 64), ("b-small.txt", "x"))
FILESLIST_SCRIPT = (
    "wait ListItem b-small.txt --timeout 600000",
    "advance 1000",
    "click MenuItem View --window shell --timeout 10000",
    "wait MenuItem 'as List' --window shell --timeout 10000",
    "key Down Down Enter",
    "wait Table Files --window files --timeout 10000",
    "advance 1000",
    "dump --window files",
    "click ColumnHeader Size --window files --timeout 10000",
    "advance 1000",
    "dump --window files",
    "click MenuItem View --window shell --timeout 10000",
    "wait MenuItem 'Show Hidden Files' --window shell --timeout 10000",
    "key Down Down Down Enter",
    "advance 1000",
    "dump --window files",
)
FILESLIST_DUMPS = [
    number
    for number, step in enumerate(FILESLIST_SCRIPT, 1)
    if step.startswith("dump")
]

# Settings' navigation stack: a pane pushed from the root, popped by its back
# button, by Go > Back in the bar and by Escape.
SETTINGSNAV_SCRIPT_PATH = "/tmp/settingsnav.script"
SETTINGSNAV_BACK = "Back to Settings"
SETTINGSNAV_SCRIPT = (
    "wait ListItem Appearance --timeout 600000",
    "do ListItem Appearance Press",
    f"wait Button '{SETTINGSNAV_BACK}' --timeout 10000",
    "advance 1000",
    "dump --window settings",
    f"do Button '{SETTINGSNAV_BACK}' Press",
    "wait ListItem Display --timeout 10000",
    "advance 1000",
    "dump --window settings",
    "do ListItem Display Press",
    f"wait Button '{SETTINGSNAV_BACK}' --timeout 10000",
    "advance 1000",
    "click MenuItem Go --window shell --timeout 10000",
    "wait MenuItem Back --window shell --timeout 10000",
    "key Down Enter",
    "wait ListItem Sound --timeout 10000",
    "advance 1000",
    "dump --window settings",
    "do ListItem Sound Press",
    f"wait Button '{SETTINGSNAV_BACK}' --timeout 10000",
    "advance 1000",
    "key Escape",
    "wait ListItem Sound --timeout 10000",
    "advance 1000",
    "dump --window settings",
)
SETTINGSNAV_DUMPS = [
    number
    for number, step in enumerate(SETTINGSNAV_SCRIPT, 1)
    if step.startswith("dump")
]

# A4: the Display pane's resolution row. The firmware framebuffer (ramfb) has
# one mode, so the drop-down and Apply are disabled with a note.
SETTINGSDISPLAY_SCRIPT_PATH = "/tmp/settingsdisplay.script"
SETTINGSDISPLAY_SCRIPT = (
    "wait ListItem Display --timeout 600000",
    "do ListItem Display Press",
    "wait Button Apply --timeout 10000",
    "advance 1000",
    "dump --window settings",
)
SETTINGSMODE_SCRIPT_PATH = "/tmp/settingsmode.script"
SETTINGSMODE_START = (
    "wait ListItem Display --timeout 600000",
    "do ListItem Display Press",
    "wait Button Apply --timeout 10000",
    "advance 1000",
    "do Button Resolution Press",
    "advance 500",
    "wait MenuItem '1024 x 768' --window settings --timeout 10000",
    "key Down Enter",
    "advance 500",
    "wait Button Apply Enabled --window settings --timeout 10000",
    "do Button Apply Press --window settings",
    "advance 1000",
    "wait Button Keep --timeout 10000",
)
# Keep: the trial shows 1024x768 and Keep makes it stay. Revert: nobody
# answers, and 16 s of the compositor's clock (the trial lasts 15) bring the
# previous mode back.
SETTINGSMODE_SCRIPTS = {
    "settings-mode-keep": SETTINGSMODE_START
    + (
        "wait Label 'Using 1024 x 768.' --window settings --timeout 600000",
        "advance 1000",
        "dump --window settings",
    ),
    "settings-mode-revert": SETTINGSMODE_START
    + (
        "advance 16000",
        "advance 500",
        "wait Label 'Went back to 1280 x 720.' --window settings "
        "--timeout 10000",
        "advance 1000",
        "dump --window settings",
    ),
}
SETTINGSMODE_KEEP_KEYS = (("shift", "tab"), ("ret",))
# The sizes the compositor logs as Resized, in order; the last is the end mode.
SETTINGSMODE_RESIZED = {
    "settings-mode-keep": ((1024, 768),),
    "settings-mode-revert": ((1024, 768), (1280, 720)),
}
SETTINGSDISPLAY_NOTE = b"This display has one resolution."
SETTINGSDISPLAY_APPLY = re.compile(rb'Button "Apply" \{([^}]*)\}')

# V2 and V4: Files opens a picture of the disk (tools/create_test_disk.py) in
# the Viewer on a double click that `uitest` makes; the window's pixels are
# read from QEMU's screen dump, as the tester's view lets `uitest` write no
# screenshot. The pictures are in four quadrants and fit at 100 %.
# The JPEG's colours are what YCbCr rounding leaves of the PNG's.
# Files drag and drop: two windows side by side, one on DRAG_FOLDER and one on
# DRAG_OTHER. `uitest` tiles them and reports the places; the tablet drags,
# since `uitest` lets go before the program under the pointer can answer. A
# drop on the Trash's place, a move into a folder, a taken name answered with
# Replace, and a move from the other window. The disk is read back with
# debugfs.
DRAG_FOLDER = f"{HOME}/drag"
DRAG_OTHER = f"{HOME}/other"
DRAG_SCRIPT_PATH = "/tmp/d"
DRAG_SCRIPT = (
    "wait ListItem d.txt --timeout 600000",
    "wait ListItem into --timeout 600000",
    "key Super+Right",
    "key Super+Tab",
    "key Super+Left",
    "advance 500",
    # The window that has the focus after this is DRAG_OTHER's.
    "click ListItem d.txt",
    "advance 500",
    "dump --desktop --bounds",
    "dump --bounds",
)
DRAG_FOCUSED = re.compile(rb'Window "Files" \{[^}]*Focused[^}]*\} (-?\d+),')
BOUNDS_LINE = re.compile(
    rb'ListItem "([^"]+)" \{[^}]*\} (-?\d+),(-?\d+) (\d+)x(\d+)'
)
VIEWER_SCRIPT_PATH = "/tmp/v"
VIEWER_PICTURES = {
    "viewer": (
        "picture.png",
        (64, 48),
        ((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)),
    ),
    "viewer-jpeg": (
        "picture.jpg",
        (64, 64),
        ((254, 0, 0), (0, 255, 1), (0, 0, 254), (255, 255, 255)),
    ),
}


def ViewerTitle(part):
    name, (width, height), _ = VIEWER_PICTURES[part]
    return f"{name} - {width} x {height}"


def ViewerScript(part):
    name = VIEWER_PICTURES[part][0]
    return (
        f"wait ListItem {name} --timeout 600000",
        f"click --double ListItem {name}",
        f"wait Image {name} --timeout 600000",
        "advance 500",
        "dump --desktop",
    )


VIEWER_DESKTOP_STEP = 5

# U2b: Files ejects the stick on Super+E, with its folder on the stick. An app
# never holds Mount, the compositor runs in a view and a person's reader has no
# Mount either, so this case runs `desktop --user root` (not a person's
# session) and `desktop` starts Files itself (--start-assistive), with all its
# rights and no view. The kernel's line, Files' places line and the
# /proc/mounts text it logs after the call must all show the stick gone. (The
# role is `assistive`, the one `uitest` would take, so the keys come from QEMU;
# the `nop` app only gives the command the --start that the harness splits its
# echo at.)
USB_EJECTED = b"Storage: sda: ejected, safe to unplug"
USB_EJECT_SECONDS = 60
# U4c, S1: a file of Home is copied to the stick with Super+C and Super+V,
# and the stick's small file back into Home, before the eject. This Files gets
# HOME=/home from the shell; ZZseed.txt sorts last there and USBFILE.TXT
# last on the stick, so End selects them. The log cannot be read while the
# guest runs, so each step waits a fixed time.
USB_SEED = "/home/ZZseed.txt"
USB_SEED_NAME = "ZZseed.txt"
USB_SEED_TEXT = "usbseed"
USB_COPY_SECONDS = 4


def Box(rows, color):
    """(left, top, right, bottom), inclusive, of the pixels of one colour."""
    found = [
        (x, y)
        for y, row in enumerate(rows)
        for x, pixel in enumerate(row)
        if pixel == color
    ]
    if not found:
        return None
    xs = [x for x, _ in found]
    ys = [y for _, y in found]
    return min(xs), min(ys), max(xs), max(ys)


TERM_LOGS = (f"{HOME}/term.log", f"{HOME}/term2.log")
TERM_COLUMNS = 80
TERM_ROWS = 24
TERM_PADDING = 8
TERM_SCROLLBAR = 12
TERM_PROMPT = len("/tmp> ")
TERM_FLOOD_STEPS = 14
TERM_FLOOD_SECONDS = 80
# Settings' rows without a shell key before (M44 D31): the search words, then
# the keys that change the row (a switch pane has the way back and the row,
# and one Tab reaches the row); the lines the shell must have written.
SETTINGS_MORE_ROWS = (
    ("snap", ("tab", "spc")),
    ("wrap", ("tab", "spc")),
    ("24-hour", ("tab", "spc")),
    ("appear", ("tab", "tab", "right", "right")),
    ("power button", ("tab", "right", "right")),
    # Four choices with long names make a drop-down: Down opens it on the
    # current one.
    ("turn off the screen", ("tab", "down", "down", "down", "ret")),
)
SETTINGS_MORE_LINES = (
    "wm.snap=off",
    "workspaces.wrap=on",
    "clock.24h=off",
    "theme.mode=auto",
    "power.button=nothing",
    "power.screen_off=10",
)
KEY_NAMES = {" ": "spc", "/": "slash", ".": "dot", "-": "minus"}


class Apps(GamesPart, ShellUi):
    """M44's apps under `desktop --user feather`, so the shell's and the
    apps' output goes to /dev/null: only the compositor's and `desktop`'s
    lines reach the serial log. APPS_PART=together has Terminal, Files and
    Settings at once (M44 G1, T49). APPS_PART=games plays featherfall and
    wickdeep in a full-screen window against the console's oracles (T48);
    GAMES_DESKTOP=ON with GRAPHICS_TEST or DUNGEON_TEST selects it for one
    game."""

    def __init__(self, args):
        super().__init__(args)
        self.apps_part = os.environ.get("APPS_PART", "") or "terminal"
        if DesktopGames() is not None:
            self.apps_part = "games"
        if self.apps_part == "games":
            self.timeout = GAMES_TIMEOUT_SECONDS
        if self.apps_part == "settings-admin":
            self.timeout = SETTINGS_ADMIN_TIMEOUT_SECONDS
        if self.apps_part not in PARTS:
            raise RuntimeError(
                f"APPS_PART={self.apps_part} is not terminal, files, "
                "settings, settings-more, settings-nav, settings-display, "
                "notes, tasks, "
                "tasks-admin, settings-admin, "
                "viewer, viewer-jpeg, files-usb, files-drag, portal, "
                "portalnotes, codefolder, filesnew, fileslist, portaldrop, "
                "sound, together or games"
            )

    @property
    def passed(self):
        return f"APPS_PART={self.apps_part}: " + super().passed

    def Command(self, run):
        started = {
            "notes": "notes,calculator",
            "tasks": "tasks,busy",
            "tasks-admin": "tasks",
            "settings-admin": "settings",
            "portal": "portaltest",
            "portalnotes": "notes",
            "codefolder": "code",
            "portaldrop": "portaltest,dragtest",
            "deliver": "files",
            "filesnew": "files",
            "fileslist": "files",
            "grants": "grantprobe",
            "fullaccess": "portaltest",
            "files": "files",
            "viewer": "files",
            "viewer-jpeg": "files",
            "files-usb": "nop",
            "files-drag": "files,files2",
            "settings": "settings",
            "sound": "settings,terminal",
            "settings-more": "settings",
            "settings-nav": "settings",
            "settings-display": "settings",
            "settings-mode-keep": "settings",
            "settings-mode-revert": "settings",
            "terminal": "terminal,terminal2",
            "together": "terminal,files,settings",
            "games": self.GamesStarted(),
        }[self.apps_part]
        hook = " --test-keys" if self.apps_part == "together" else ""
        compositor = "--log --dev"
        if self.apps_part == "tasks":
            compositor += (
                f" --start-role tester 'uitest --script {TASKS_SCRIPT_PATH}'"
            )
        if self.apps_part == "tasks-admin":
            compositor += (
                f" --start-role tester 'uitest --script {TASKS_SCRIPT_PATH}'"
            )
        if self.apps_part == "settings-admin":
            # The dock's poll brings a new zone to the bar.
            if run == 2:
                hook = " --dock"
            compositor += (
                " --start-role tester 'uitest --script "
                f"{SETTINGS_ADMIN_SCRIPT_PATHS[run]}'"
            )
        if self.apps_part in VIEWER_PICTURES:
            compositor += (
                f" --start-role tester 'uitest --script {VIEWER_SCRIPT_PATH}'"
            )
        if self.apps_part == "files-drag":
            compositor += (
                f" --start-role tester 'uitest --script {DRAG_SCRIPT_PATH}'"
            )
        if self.apps_part == "sound":
            compositor += (
                f" --start-role tester 'uitest --script {SOUND_SCRIPT_PATH}'"
            )
        if self.apps_part == "portal":
            compositor += (
                f" --start-role tester 'uitest --script {PORTAL_SCRIPT_PATH}'"
            )
        if self.apps_part == "portalnotes":
            compositor += (
                " --start-role tester 'uitest --script "
                f"{PORTALNOTES_SCRIPT_PATH}'"
            )
        if self.apps_part == "codefolder":
            compositor += (
                " --start-role tester 'uitest --script "
                f"{CODEFOLDER_SCRIPT_PATH}'"
            )
        if self.apps_part == "deliver":
            compositor += (
                f" --start-role tester 'uitest --script {DELIVER_SCRIPT_PATH}'"
            )
        if self.apps_part == "filesnew":
            script = FILESNEW_SCRIPT_PATH
            compositor += f" --start-role tester 'uitest --script {script}'"
        if self.apps_part == "settings-nav":
            script = SETTINGSNAV_SCRIPT_PATH
            compositor += f" --start-role tester 'uitest --script {script}'"
        if self.apps_part == "settings-display":
            script = SETTINGSDISPLAY_SCRIPT_PATH
            compositor += f" --start-role tester 'uitest --script {script}'"
        if self.apps_part.startswith("settings-mode"):
            script = SETTINGSMODE_SCRIPT_PATH
            compositor += f" --start-role tester 'uitest --script {script}'"
        if self.apps_part == "fileslist":
            script = FILESLIST_SCRIPT_PATH
            compositor += f" --start-role tester 'uitest --script {script}'"
        if self.apps_part == "fullaccess":
            compositor += (
                " --start-role tester 'uitest --script "
                f"{FULLACCESS_SCRIPT_PATH}'"
            )
        user = USER
        reader = ""
        if self.apps_part == "files-usb":
            user = "root"
            reader = (
                f'--start-assistive "files --log {FILES_LOG} {STICK_POINT}" '
            )
        return (
            f"desktop --user {user} --log --apps /tmp/apps "
            f"--start {started} {reader}"
            f'--shell "deskshell --log {STATUS} --apps /tmp/apps{hook}" '
            f'--compositor "{compositor}"\n'
        )

    def Main(self):
        yield from self.PartMain()
        if self.failure is None:
            yield from self.LogOutAndSync()

    def LogOutAndSync(self):
        # Check reads the disk after QEMU is killed, and the writeback task
        # runs only every 5 s: what the last steps wrote may still be cached.
        self.stage = "logging out for the sync"
        mark = len(self.out)
        self.Type(b"\x03")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield
        self.stage = "the sync before the disk is read"
        mark = len(self.out)
        self.Type(b"sync\n")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield

    def WavPath(self):
        return os.path.join(self.args.build_dir, "apps-sound.wav")

    def QemuArguments(self):
        arguments = super().QemuArguments()
        if self.apps_part != "sound":
            return arguments
        return [
            *arguments,
            "-audiodev",
            f"wav,id=sound0,path={self.WavPath()},out.frequency=48000"
            ",out.channels=2,out.format=s16",
            "-device",
            "virtio-sound-pci,audiodev=sound0,streams=1",
        ]

    def SoundMain(self):
        """Neither program is root or holds Seat: the Sound pane's slider and
        test tone and a `beep` typed into Terminal work for `feather`."""
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo name=Terminal > /tmp/apps/terminal.app",
            "echo command=/system/terminal >> /tmp/apps/terminal.app",
            f'echo "{SOUND_SCRIPT[0]}" > {SOUND_SCRIPT_PATH}',
            *(
                f'echo "{line}" >> {SOUND_SCRIPT_PATH}'
                for line in SOUND_SCRIPT[1:]
            ),
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        for number, line in enumerate(SOUND_SCRIPT, 1):
            self.stage = f"the Sound pane's script, step {number}"
            while (code := Segment(self.out[mark:], number)[1]) is None:
                yield
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({line}) exited with {code}"
                )
                return
        yield from self.Raise("Terminal")
        self.TypeLine(f"beep -f {SOUND_TONES[1]} -d 1000")
        yield from self.Wait(6, "the beep typed into Terminal")

    def SoundCheck(self):
        if not os.path.exists(self.WavPath()):
            return "QEMU wrote no wav file"
        left = ReadWav(self.WavPath())
        if left is None:
            return "the wav file is not 48 kHz stereo 16-bit"
        for tone in SOUND_TONES:
            heard = sum(
                Amplitude(left[start : start + WAV_WINDOW], tone)
                > AMPLITUDE / 8
                for start in range(0, len(left) - WAV_WINDOW, WAV_WINDOW)
            )
            if heard < MINIMUM_WINDOWS:
                return f"the {tone} Hz tone is not in the wav file"
        return None

    def PartMain(self):
        if self.apps_part == "sound":
            yield from self.SoundMain()
            return
        if self.apps_part == "together":
            yield from self.TogetherMain()
            return
        if self.apps_part == "terminal":
            yield from self.TerminalMain()
            return
        if self.apps_part == "games":
            yield from self.GamesMain()
            return
        if self.apps_part == "settings":
            yield from self.SettingsMain()
            return
        if self.apps_part == "settings-more":
            yield from self.SettingsMoreMain()
            return
        if self.apps_part == "files":
            yield from self.FilesMain()
            return
        if self.apps_part == "tasks":
            yield from self.TasksMain()
            return
        if self.apps_part == "tasks-admin":
            yield from self.TasksAdminMain()
            return
        if self.apps_part == "settings-admin":
            yield from self.SettingsAdminMain()
            return
        if self.apps_part in VIEWER_PICTURES:
            yield from self.ViewerMain()
            return
        if self.apps_part == "files-drag":
            yield from self.FilesDragMain()
            return
        if self.apps_part == "files-usb":
            yield from self.FilesUsbMain()
            return
        if self.apps_part == "portal":
            yield from self.PortalMain()
            return
        if self.apps_part == "portalnotes":
            yield from self.PortalNotesMain()
            return
        if self.apps_part == "codefolder":
            yield from self.CodeFolderMain()
            return
        if self.apps_part == "deliver":
            yield from self.DeliverMain()
            return
        if self.apps_part == "filesnew":
            yield from self.FilesNewMain()
            return
        if self.apps_part == "fileslist":
            yield from self.FilesListMain()
            return
        if self.apps_part == "settings-nav":
            yield from self.SettingsNavMain()
            return
        if self.apps_part == "settings-display":
            yield from self.SettingsDisplayMain()
            return
        if self.apps_part.startswith("settings-mode"):
            yield from self.SettingsModeMain()
            return
        if self.apps_part == "portaldrop":
            yield from self.PortalDropMain()
            return
        if self.apps_part == "grants":
            yield from self.GrantsMain()
            return
        if self.apps_part == "fullaccess":
            yield from self.FullAccessMain()
            return
        if self.apps_part != "notes":
            yield from super().Main()
            return
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            f"write {NOTES_FILE} seed",
            f"chown 1000 {NOTES_FILE}",
            "echo name=Notes > /tmp/apps/notes.app",
            f"echo command=/system/notes {NOTES_FILE} >> /tmp/apps/notes.app",
            "echo name=Calculator > /tmp/apps/calculator.app",
            f"echo command=/system/calculator --log {CALC_LOG}"
            " >> /tmp/apps/calculator.app",
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Notes and Calculator windows",
            lambda scene: (
                self.Frame(scene, "Notes") is not None
                and self.Frame(scene, "Calculator") is not None
            ),
        )
        time.sleep(2)
        yield from self.Switch("Calculator")
        for key in ("1", "2", ("shift", "8"), "1", "2", "ret"):
            self.Tap(*(key if isinstance(key, tuple) else (key,)))
            time.sleep(0.3)
        time.sleep(1)
        yield from self.Switch("Notes")
        self.Chord(("ctrl", True))
        self.Tap("a")
        self.Chord(("ctrl", False))
        for letter in TYPED:
            self.Tap("spc" if letter == " " else letter)
            time.sleep(0.3)
        time.sleep(1)
        yield from self.Switch("Calculator")
        scene = self.SceneOf(0)
        frame = self.Frame(scene, "Calculator")
        border = (frame["w"] - CALC_SIZE[0]) // 2
        left = frame["x"] + border + CALC_MARGIN
        top = frame["y"] + frame["h"] - CALC_SIZE[1] - border
        keys_top = top + CALC_MARGIN + CALC_DISPLAY + CALC_MARGIN
        key_width = (CALC_SIZE[0] - 2 * CALC_MARGIN) / CALC_COLUMNS
        row_height = (CALC_SIZE[1] - CALC_MARGIN - keys_top + top) / CALC_ROWS
        for key in "7*8=":
            row, column = CLICKED_ROWS[key]
            self.Click(
                (
                    int(left + (column + 0.5) * key_width),
                    int(keys_top + (row + 0.5) * row_height),
                )
            )
            time.sleep(0.5)
        time.sleep(1)
        yield from self.Switch("Notes")
        self.SuperKey("w")
        self.stage = "the window kept open for the question about the changes"
        until = time.monotonic() + 4
        while time.monotonic() < until:
            yield
        scene = self.SceneOf(0)
        if scene is None or self.Frame(scene, "Notes") is None:
            self.failure = "Close with changes closed the window unasked"
            return
        self.Tap("esc")
        time.sleep(1)
        self.SuperKey("s")
        time.sleep(3)
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Until(
            mark,
            "the window closed after the save",
            lambda scene: self.Frame(scene, "Notes") is None,
        )

    def NewFolder(self, name):
        self.SuperShiftKey("n")
        time.sleep(1.5)
        self.Tap("f2")
        time.sleep(1.5)
        for letter in name:
            self.Tap(letter)
            time.sleep(0.3)
        self.Tap("ret")
        time.sleep(1.5)

    def TypeLine(self, text, enter=True):
        for letter in text:
            self.Tap(KEY_NAMES.get(letter, letter))
            time.sleep(0.3)
        if enter:
            self.Tap("ret")

    def Wait(self, seconds, what):
        self.stage = what
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            yield

    def TerminalMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = ["mkdir /tmp/apps"]
        lines.append("write /tmp/f0 " + "flood-line-" + "x" * 50)
        for step in range(TERM_FLOOD_STEPS):
            lines.append(f"cat /tmp/f{step} >> /tmp/f{step + 1}")
            lines.append(f"cat /tmp/f{step} >> /tmp/f{step + 1}")
        for name, log in zip(("terminal", "terminal2"), TERM_LOGS):
            lines += [
                f"echo name={name} > /tmp/apps/{name}.app",
                f"echo command=/system/terminal --log {log}"
                f" >> /tmp/apps/{name}.app",
            ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "two Terminal windows",
            lambda scene: (
                sum(frame["title"] == "Terminal" for frame in scene.frames)
                == 2
            ),
        )
        yield from self.Wait(4, "after the window opened")
        self.TypeLine("echo marker1")
        yield from self.Wait(3, "after echo")
        self.TypeLine("env")
        yield from self.Wait(3, "after env")
        self.TypeLine("vi /tmp/vi.txt")
        yield from self.Wait(4, "vi started")
        self.TypeLine("i", enter=False)
        self.TypeLine("viok", enter=False)
        self.Tap("esc")
        time.sleep(1)
        self.Tap("shift", "semicolon")
        self.TypeLine("wq")
        yield from self.Wait(4, "vi ended")
        self.TypeLine("cat /tmp/vi.txt")
        yield from self.Wait(3, "after cat of the vi file")
        self.TypeLine("top")
        yield from self.Wait(6, "top started")
        self.TypeLine("q", enter=False)
        yield from self.Wait(3, "top ended")
        self.TypeLine(f"cat /tmp/f{TERM_FLOOD_STEPS}")
        self.TypeLine("echo floodkey")
        yield from self.Wait(TERM_FLOOD_SECONDS // 2, "the cat of 1 MiB (1)")
        yield from self.Wait(TERM_FLOOD_SECONDS // 2, "the cat of 1 MiB (2)")
        self.TypeLine("cd /tmp")
        yield from self.Wait(3, "after cd")
        self.TypeLine("zzcopyword", enter=False)
        yield from self.Wait(3, "after the word was typed")
        scene = self.SceneOf(0)
        frame = scene.frames[-1]
        content_width = frame["w"] - 2 * BORDER
        cell_width = (
            content_width - 2 * TERM_PADDING - TERM_SCROLLBAR
        ) / TERM_COLUMNS
        content_height = frame["h"] - 2 * BORDER - TITLE_BAR
        cell_height = (content_height - 2 * TERM_PADDING) / TERM_ROWS
        left = frame["x"] + BORDER + TERM_PADDING
        top = frame["y"] + BORDER + TITLE_BAR + TERM_PADDING
        self.DoubleClick(
            (
                int(left + (TERM_PROMPT + 4.5) * cell_width),
                int(top + (TERM_ROWS - 0.5) * cell_height),
            )
        )
        time.sleep(1)
        self.SuperKey("c")
        time.sleep(1)
        self.SuperKey("tab")
        yield from self.Wait(3, "after the copy")
        self.SuperKey("v")
        yield from self.Wait(5, "after the paste")
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Wait(3, "closing the first window")
        self.SuperKey("w")
        yield from self.Until(
            mark,
            "both Terminal windows closed",
            lambda scene: self.Frame(scene, "Terminal") is None,
        )

    def TerminalCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            logs = [
                Debugfs(debugfs, str(volume), f"cat {log}").decode(
                    errors="replace"
                )
                for log in TERM_LOGS
            ]
            clean = E2fsck(str(volume))
        if clean is not None:
            return clean
        lines = [log.split("\n") for log in logs]
        driven = [index for index in (0, 1) if "marker1" in lines[index]]
        if len(driven) != 1:
            return f"marker1 is not in exactly one log: {logs!r}"
        first, other = driven[0], 1 - driven[0]
        if "PATH=/bin:/sbin:/system:/opt/dev:/opt/bin" not in lines[first]:
            return (
                "the Terminal's PATH lacks /opt/dev:/opt/bin: "
                f"{logs[first][-600:]!r}"
            )
        for wanted in ("viok", "floodkey"):
            if wanted not in lines[first]:
                return (
                    f"{TERM_LOGS[first]} lacks {wanted}: "
                    f"{logs[first][-600:]!r}"
                )
        if not any(line.startswith("flood-line-") for line in lines[first]):
            return f"{TERM_LOGS[first]} never showed the flood"
        if not any("zzcopyword" in line for line in lines[other]):
            return (
                f"{TERM_LOGS[other]} never received the pasted word: "
                f"{logs[other][-600:]!r}"
            )
        return None

    def FilesMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            f"write {FILES_SEED} seed",
            f"chown {USER} {FILES_SEED}",
            f"mkdir {STICK_POINT}",
            "echo name=Files > /tmp/apps/files.app",
            f"echo command=/system/files --log {FILES_LOG} {HOME}"
            " >> /tmp/apps/files.app",
        ):
            yield from self.Shell(line)
        yield from self.FilesStick()
        if self.failure is not None:
            return
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Files window",
            lambda scene: self.Frame(scene, "Files") is not None,
        )
        time.sleep(2)
        yield from self.Switch("Files")
        self.NewFolder(KEPT)
        yield from self.FilesSubmenu()
        if self.failure is not None:
            return
        self.NewFolder(TRASHED)
        self.Tap("delete")
        time.sleep(2)
        self.NewFolder(DELETED)
        self.Chord(("shift", True))
        self.Tap("delete")
        self.Chord(("shift", False))
        time.sleep(2)
        self.Tap("tab")
        time.sleep(1)
        self.Tap("spc")
        time.sleep(2)
        self.SuperKey("r")
        time.sleep(2)
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Until(
            mark,
            "the Files window closed",
            lambda scene: self.Frame(scene, "Files") is None,
        )

    def FilesSubmenu(self):
        """Opens the selected item's context menu by key, then its "Open With"
        child menu: a popup of a popup, beside its parent."""
        self.stage = "the Open With child menu"
        mark = len(self.out)
        self.Tap("shift", "f10")
        for count in (1, 2):
            deadline = time.monotonic() + 30
            while len(POPUP_MAPPED.findall(self.out[mark:])) < count:
                if time.monotonic() > deadline:
                    self.failure = f"popup {count} never mapped"
                    return
                yield
            if count == 1:
                time.sleep(1)
                self.Tap("down")
                time.sleep(1)
                self.Tap("down")
                time.sleep(1)
                self.Tap("right")
        menu, child = [
            (int(x), int(w))
            for x, w in POPUP_MAPPED.findall(self.out[mark:])[:2]
        ]
        # Beside the menu, on either side: their shadows may overlap.
        if abs(child[0] - menu[0]) < min(child[1], menu[1]) // 2:
            self.failure = f"the child menu covers its parent: {menu} {child}"
            return
        time.sleep(1)
        self.Tap("esc")
        time.sleep(1)
        self.Tap("esc")
        time.sleep(2)

    def Qmp(self, execute, arguments):
        self.command_id += 1
        SendQmpCommand(self.channel, self.command_id, execute, arguments)

    def FilesStick(self):
        """Plugs a FAT stick and mounts it before the desktop starts: the
        serial shell is not free afterwards, so the hot-plugged row is
        covered by the unit tests only."""
        image = Path(self.args.disk).parent / "files-usb.img"
        usb_disks.BuildPartitioned(image)
        self.Qmp(
            "blockdev-add",
            {
                "driver": "raw",
                "node-name": "filesusb",
                "file": {"driver": "file", "filename": str(image)},
            },
        )
        mark = len(self.out)
        self.Qmp(
            "device_add",
            {
                "driver": "usb-storage",
                "bus": "xhci.0",
                "drive": "filesusb",
                "removable": True,
                "id": "filesstick",
            },
        )
        self.stage = "the stick's enumeration"
        deadline = time.monotonic() + STICK_PLUG_SECONDS
        while b"Storage: sda2: ext2, " not in self.out[mark:]:
            if time.monotonic() > deadline:
                self.failure = "the stick was never enumerated"
                return
            yield
        yield from self.Shell(f"mount -t fat16 sda1 {STICK_POINT}")

    def FilesCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            home = Debugfs(debugfs, str(volume), f"ls -p {HOME}").decode()
            trash = Debugfs(
                debugfs, str(volume), f"ls -p {HOME}/.trash/files"
            ).decode()
            info = Debugfs(
                debugfs, str(volume), f"cat {HOME}/.trash/info/{TRASHED}.info"
            ).decode()
            log = Debugfs(debugfs, str(volume), f"cat {FILES_LOG}").decode()
            clean = E2fsck(str(volume))
        if clean is not None:
            return clean
        for name in (KEPT, "hello.txt", ".trash"):
            if f"/{name}/" not in home:
                return f"{HOME} lacks {name}: {home!r}"
        if f"/{TRASHED}/" in home:
            return f"{HOME} still holds {TRASHED}: {home!r}"
        for where, listing in ((HOME, home), ("the trash", trash)):
            if f"/{DELETED}/" in listing:
                return f"{where} still holds {DELETED}: {listing!r}"
        if f"/{TRASHED}/" not in trash:
            return f"the trash's files lack {TRASHED}: {trash!r}"
        if f"path={HOME}/{TRASHED}" not in info:
            return f"the info file does not name the origin: {info!r}"
        lines = log.split("\n")
        # The stick's ext2 volume is not mounted and has a row of its own.
        if (
            f"places {STICK_POINT} fat16 rw /media/FEATHEREXT2 ext2 rw"
            not in lines
        ):
            return f"{FILES_LOG} never listed the stick's row: {lines!r}"
        for name in ("hello.txt", KEPT, TRASHED, DELETED):
            if f"name {name}" not in lines:
                return f"{FILES_LOG} never listed {name}: {lines!r}"
        return None

    def FilesDragMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = [
            "mkdir /tmp/apps",
            *ICON_VIEW_SETUP,
            f"mkdir {DRAG_FOLDER}",
            f"mkdir {DRAG_FOLDER}/into",
            f"mkdir {DRAG_OTHER}",
            f"echo new > {DRAG_FOLDER}/a.txt",
            f"echo old > {DRAG_FOLDER}/into/a.txt",
            f"echo two > {DRAG_FOLDER}/b.txt",
            f"echo three > {DRAG_FOLDER}/c.txt",
            f"echo four > {DRAG_OTHER}/d.txt",
        ]
        for path in (
            DRAG_FOLDER,
            f"{DRAG_FOLDER}/into",
            f"{DRAG_FOLDER}/into/a.txt",
            DRAG_OTHER,
            f"{DRAG_FOLDER}/a.txt",
            f"{DRAG_FOLDER}/b.txt",
            f"{DRAG_FOLDER}/c.txt",
            f"{DRAG_OTHER}/d.txt",
        ):
            lines.append(f"chown 1000 {path}")
        for app, folder in (("files", DRAG_FOLDER), ("files2", DRAG_OTHER)):
            lines.append(f"echo name={app} > /tmp/apps/{app}.app")
            lines.append(
                f"echo command=/system/files {folder} >> /tmp/apps/{app}.app"
            )
        lines.append(f'echo "{DRAG_SCRIPT[0]}" > {DRAG_SCRIPT_PATH}')
        lines += [
            f'echo "{line}" >> {DRAG_SCRIPT_PATH}' for line in DRAG_SCRIPT[1:]
        ]
        for line in lines:
            yield from self.Shell(line)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        for number in range(1, len(DRAG_SCRIPT) + 1):
            self.stage = f"drag script step {number}"
            while Segment(self.out, number)[1] is None:
                yield
            text, code = Segment(self.out, number)
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({DRAG_SCRIPT[number - 1]}) "
                    f"exited with {code}: {text!r}"
                )
                return
        yield from self.Wait(3, "the time released after the script")
        focused = DRAG_FOCUSED.search(
            Segment(self.out, len(DRAG_SCRIPT) - 1)[0]
        )
        if focused is None:
            self.failure = "no window has the focus"
            return
        places = self.DragPlaces(
            Segment(self.out, len(DRAG_SCRIPT))[0], int(focused[1])
        )
        # Each takes the last item of its window, so the others stay put.
        for source, target in (
            (("folder", b"c.txt"), ("folder", b"Trash")),
            (("folder", b"b.txt"), ("folder", b"into")),
            (("folder", b"a.txt"), ("folder", b"into")),
            (("other", b"d.txt"), ("folder", b"into")),
        ):
            if source not in places or target not in places:
                self.failure = f"no {source} or {target} in {places}"
                return
            self.DragTablet(places[source], places[target])
            yield from self.Wait(5, f"the drop of {source[1]!r}")
            if source[1] == b"a.txt":
                # The question: Tab goes from Keep Both to Replace.
                self.Tap("tab")
                time.sleep(1)
                self.Tap("spc")
                yield from self.Wait(5, "the Replace")

    def DragPlaces(self, dump, other_left):
        """The screen pixel at the middle of each list item of `dump`, keyed
        by the window's folder and the name."""
        places = {}
        for text in dump.split(b'Window "Files"')[1:3]:
            other = b'ListItem "d.txt"' in text
            left = other_left if other else 512 - other_left
            for name, x, y, width, height in BOUNDS_LINE.findall(text):
                places[("other" if other else "folder", name)] = (
                    left + BORDER + int(x) + int(width) // 2,
                    28 + TITLE_BAR + int(y) + int(height) // 2,
                )
        return places

    def DragTablet(self, start, end):
        self.Hold(start)
        for step in range(1, 9):
            time.sleep(0.3)
            self.Move(
                tuple(a + (b - a) * step // 8 for a, b in zip(start, end))
            )
        time.sleep(2)
        self.Drop()

    def FilesDragCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)

            def Read(command):
                return Debugfs(debugfs, str(volume), command).decode()

            listings = {
                where: Read(f"ls -p {where}")
                for where in (
                    DRAG_FOLDER,
                    f"{DRAG_FOLDER}/into",
                    DRAG_OTHER,
                    f"{HOME}/.trash/files",
                )
            }
            replaced = Read(f"cat {DRAG_FOLDER}/into/a.txt")
            clean = E2fsck(str(volume))
        if clean is not None:
            return clean
        folder, into, other, trash = listings.values()
        for name in ("a.txt", "b.txt", "d.txt"):
            if f"/{name}/" not in into:
                return f"into lacks {name}: {into!r}"
        for name in ("a.txt", "b.txt", "c.txt"):
            if f"/{name}/" in folder:
                return f"{DRAG_FOLDER} still holds {name}: {folder!r}"
        if "/d.txt/" in other:
            return f"{DRAG_OTHER} still holds d.txt: {other!r}"
        if "/c.txt/" not in trash:
            return f"the trash lacks c.txt: {trash!r}"
        if replaced != "new\n":
            return f"into/a.txt was not replaced: {replaced!r}"
        if "/.replac" in into or "/.replac" in folder:
            return f"a temporary folder was left: {folder!r} {into!r}"
        return None

    def FilesUsbMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            f"mkdir {STICK_POINT}",
            f"write {USB_SEED} {USB_SEED_TEXT}",
            "echo name=Nop > /tmp/apps/nop.app",
            "echo command=/system/echo >> /tmp/apps/nop.app",
        ):
            yield from self.Shell(line)
        yield from self.FilesStick()
        if self.failure is not None:
            return
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Files window",
            lambda scene: self.Frame(scene, "Files") is not None,
        )
        time.sleep(2)
        yield from self.Switch("Files")
        self.stage = "copying between Home and the stick"
        self.Tap("end")
        time.sleep(1)
        self.SuperKey("c")
        time.sleep(1)
        self.Tap("f6")
        time.sleep(1)
        self.Tap("home")
        time.sleep(USB_COPY_SECONDS)
        self.SuperKey("v")
        time.sleep(USB_COPY_SECONDS)
        self.Tap("f6")
        time.sleep(1)
        self.Tap("f6")
        time.sleep(1)
        self.Tap("end")
        time.sleep(1)
        self.SuperKey("c")
        time.sleep(1)
        self.Tap("f6")
        time.sleep(1)
        # The last row is the stick's unmounted ext2 volume; its mounted one
        # is above it.
        self.Tap("end")
        time.sleep(1)
        self.Tap("up")
        time.sleep(USB_COPY_SECONDS)
        self.SuperKey("v")
        time.sleep(USB_COPY_SECONDS)
        self.SuperKey("e")
        self.stage = "the kernel's line that the stick is ejected"
        deadline = time.monotonic() + USB_EJECT_SECONDS
        while USB_EJECTED not in self.out[mark:]:
            if time.monotonic() > deadline:
                self.failure = "the kernel never said the stick was ejected"
                return
            yield
        time.sleep(3)

    def FilesUsbCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            log = Debugfs(debugfs, str(volume), f"cat {FILES_LOG}").decode()
            seed = Debugfs(debugfs, str(volume), f"cat {USB_SEED}")
            back = Debugfs(
                debugfs, str(volume), f"cat /home/{usb_disks.SMALL_FILE}"
            )
            clean = E2fsck(str(volume))
        if clean is not None:
            return clean
        image = Path(self.args.disk).parent / "files-usb.img"
        spec = MtoolsSpec(image, usb_disks.FAT16_START)
        if not seed or Mtype(spec, USB_SEED_NAME) != seed:
            return f"the stick's {USB_SEED_NAME} is not Home's: {seed!r}"
        if back != usb_disks.SMALL_CONTENTS:
            return f"Home's {usb_disks.SMALL_FILE} is wrong: {back!r}"
        fat = FsckFat(
            image,
            usb_disks.FAT16_START,
            usb_disks.FAT16_START + usb_disks.FAT16_SECTORS,
        )
        if fat is not None:
            return fat
        lines = log.split("\n")
        places = [line for line in lines if line.startswith("places")]
        if not any(STICK_POINT in line for line in places):
            return f"{FILES_LOG} never showed the stick's row: {lines!r}"
        if STICK_POINT in places[-1]:
            return f"the last places line still has the stick: {places[-1]!r}"
        mounts = [line for line in lines if line.startswith("mounts")]
        if not mounts:
            return f"{FILES_LOG} has no mounts line: {lines!r}"
        if STICK_POINT in mounts[-1] or len(mounts[-1]) <= len("mounts "):
            return f"the mounts line after the eject is wrong: {mounts[-1]!r}"
        return None

    def ViewerMain(self):
        script, title = (
            ViewerScript(self.apps_part),
            ViewerTitle(self.apps_part),
        )
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            *ICON_VIEW_SETUP,
            "echo name=Files > /tmp/apps/files.app",
            f"echo command=/system/files {HOME} >> /tmp/apps/files.app",
            "echo name=Viewer > /tmp/apps/viewer.app",
            "echo command=/system/viewer >> /tmp/apps/viewer.app",
            "echo rights=ipc >> /tmp/apps/viewer.app",
            f'echo "{script[0]}" > {VIEWER_SCRIPT_PATH}',
            *(f'echo "{line}" >> {VIEWER_SCRIPT_PATH}' for line in script[1:]),
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            f"the Viewer window titled {title}",
            lambda scene: self.Frame(scene, title) is not None,
        )
        self.stage = "the script that reads the desktop's windows"
        while Segment(self.out, len(script))[1] is None:
            yield
        self.failure = self.ViewerChecked()
        if self.failure is not None:
            return
        self.stage = "the picture on the screen"
        # No Super+Tab: a window Files asked for must be in front by itself.
        scene = self.SceneOf(0)
        if not self.Focused(scene, title):
            self.failure = f"{title} is not on top with the focus"
            return
        time.sleep(1)
        frame = self.Frame(scene, title)
        failure = self.Dump(lambda pixels: self.ViewerPicture(pixels, frame))
        if failure is not None:
            self.failure = failure

    def ViewerChecked(self):
        script, title = (
            ViewerScript(self.apps_part),
            ViewerTitle(self.apps_part),
        )
        for number in range(1, len(script) + 1):
            text, code = Segment(self.out, number)
            if code != 0:
                return (
                    f"uitest step {number} ({script[number - 1]}) "
                    f"exited with {code}: {text!r}"
                )
        if title.encode() not in Segment(self.out, VIEWER_DESKTOP_STEP)[0]:
            return f"the desktop's windows do not name {title}"
        return None

    def ViewerPicture(self, pixels, frame):
        rows = [
            [
                tuple(pixels[3 * (y * self.width + x) :][:3])
                for x in range(frame["x"], frame["x"] + frame["w"])
            ]
            for y in range(frame["y"], frame["y"] + frame["h"])
        ]
        _name, size, colors = VIEWER_PICTURES[self.apps_part]
        # White is also the title's and the pointer's, so the red quadrant
        # places the other three.
        half_x, half_y = size[0] // 2, size[1] // 2
        red = Box(rows, colors[0])
        if red is None or (red[2] - red[0] + 1, red[3] - red[1] + 1) != (
            half_x,
            half_y,
        ):
            return f"the red quadrant is not {half_x} x {half_y}: {red}"
        for index, color in enumerate(colors[1:], 1):
            left = red[0] + half_x * (index % 2)
            top = red[1] + half_y * (index // 2)
            for row in rows[top : top + half_y]:
                if row[left : left + half_x] != [color] * half_x:
                    return f"quadrant {index} is not {color}"
        return None

    def TasksMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "echo name=Task Manager > /tmp/apps/tasks.app",
            "echo command=/system/taskmanager >> /tmp/apps/tasks.app",
            "echo role=tasks >> /tmp/apps/tasks.app",
            "echo flags=single >> /tmp/apps/tasks.app",
            "echo name=Busy > /tmp/apps/busy.app",
            f"echo command={TASKS_BUSY} >> /tmp/apps/busy.app",
            f'echo "{TASKS_SCRIPT[0]}" > {TASKS_SCRIPT_PATH}',
            *(
                f'echo "{line}" >> {TASKS_SCRIPT_PATH}'
                for line in TASKS_SCRIPT[1:]
            ),
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Task Manager window",
            lambda scene: self.Frame(scene, "Task Manager") is not None,
        )
        self.stage = "the script that ends the busy program"
        while Segment(self.out, len(TASKS_SCRIPT))[1] is None:
            yield
        self.failure = self.TasksChecked()
        if self.failure is not None:
            return
        # The sampler reads once a second while the window is drawn.
        time.sleep(4)
        yield from self.Switch("Task Manager")
        # Tab focuses the tab strip; Right selects Performance, then Services.
        for key in ("tab", "right", "right"):
            self.Tap(key)
            time.sleep(0.5)
        time.sleep(4)
        scene = self.SceneOf(0)
        if scene is None or self.Frame(scene, "Task Manager") is None:
            self.failure = "the Task Manager window ended on its own"
            return
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Until(
            mark,
            "the window closed",
            lambda scene: self.Frame(scene, "Task Manager") is None,
        )

    def TasksAdminMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "echo name=Task Manager > /tmp/apps/tasks.app",
            "echo command=/system/taskmanager >> /tmp/apps/tasks.app",
            "echo role=tasks >> /tmp/apps/tasks.app",
            "echo flags=single >> /tmp/apps/tasks.app",
            f'echo "{TASKS_ADMIN_SCRIPT[0]}" > {TASKS_SCRIPT_PATH}',
            *(
                f'echo "{line}" >> {TASKS_SCRIPT_PATH}'
                for line in TASKS_ADMIN_SCRIPT[1:]
            ),
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Task Manager window",
            lambda scene: self.Frame(scene, "Task Manager") is not None,
        )
        self.stage = "the script that stops and starts services"
        while Segment(self.out, len(TASKS_ADMIN_SCRIPT))[1] is None:
            yield
        self.failure = self.TasksAdminChecked()
        if self.failure is not None:
            return
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Until(
            mark,
            "the window closed",
            lambda scene: self.Frame(scene, "Task Manager") is None,
        )
        # What init says is read over the serial line, once the desktop is
        # gone: the console is the desktop's until then.
        self.stage = "the shell again"
        mark = len(self.out)
        self.Type(b"\x03")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield
        self.stage = "service list"
        mark = len(self.out)
        self.Type(b"service list\n")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield
        listed = self.out[mark:]
        if re.search(rb"^dhcp +stopped\b", listed, re.MULTILINE) is None:
            self.failure = "service list does not show dhcp stopped"
        elif re.search(rb"^httpd +running\b", listed, re.MULTILINE) is None:
            self.failure = "service list does not show httpd running"

    def TasksAdminChecked(self):
        steps = {}
        for number in range(1, len(TASKS_ADMIN_SCRIPT) + 1):
            steps[number] = Segment(self.out, number)
        for number, (_text, code) in steps.items():
            if code != 0:
                return (
                    f"uitest step {number} ({TASKS_ADMIN_SCRIPT[number - 1]}) "
                    f"exited with {code}"
                )

        def Button(text, name):
            return re.search(rb'Button "' + name + rb'" \{([^}]*)\}', text)

        running = steps[TASKS_ADMIN_RUNNING][0]
        stop, start = Button(running, b"Stop"), Button(running, b"Start")
        if stop is None or b"Enabled" not in stop.group(1):
            return "Stop was not enabled for the running dhcp"
        if start is None or b"Enabled" in start.group(1):
            return "Start was enabled for the running dhcp"
        if b"Stop the service dhcp" not in steps[TASKS_ADMIN_ASKED][0]:
            return "the dialog did not say what Stop asks"
        refused = steps[TASKS_ADMIN_REFUSED][0]
        if b"Not changed" not in refused:
            return "a wrong password did not show Not changed"
        if b"sudo: wrong password" not in refused:
            return "Not changed did not show sudo's line"
        for number, name, word in (
            (TASKS_ADMIN_STOPPED, b"dhcp", b"Stopped"),
            (TASKS_ADMIN_STARTED, b"httpd", b"Running"),
        ):
            if (
                re.search(
                    rb'Row "'
                    + name
                    + rb'" \{[^}]*\}\s+Cell "'
                    + name
                    + rb'" \{[^}]*\}\s+Cell "'
                    + word
                    + rb'"',
                    steps[number][0],
                )
                is None
            ):
                return f"{name.decode()} is not {word.decode()} in the list"
        return None

    def SettingsAdminMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = [
            "mkdir /tmp/apps",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo flags=single >> /tmp/apps/settings.app",
        ]
        for script, path in zip(
            SETTINGS_ADMIN_SCRIPTS, SETTINGS_ADMIN_SCRIPT_PATHS
        ):
            lines.append(f'echo "{script[0]}" > {path}')
            lines.extend(f'echo "{line}" >> {path}' for line in script[1:])
        for line in lines:
            yield from self.Shell(line)

        steps = yield from self.SettingsAdminSession(0)
        if self.failure is not None:
            return
        web = [
            re.search(rb'Switch "Web server" \{([^}]*)\}', steps[number])
            for number in self.DumpSteps(0)[:2]
        ]
        if None in web:
            self.failure = "the Web server switch is not in the dump"
        elif b"Checked" in web[0].group(1):
            self.failure = "Web server was on before it was switched"
        elif b"Checked" not in web[1].group(1):
            self.failure = "Web server is not on after the dialog"
        if self.failure is not None:
            return
        output = yield from self.Serial("fetch http://127.0.0.1/")
        if SETTINGS_ADMIN_PAGE not in output:
            self.failure = "fetch did not return the /srv/www index"
            return
        yield from self.SudoAccepts("feather2", "feather")
        if self.failure is not None:
            return

        yield from self.SettingsAdminSession(1)
        if self.failure is not None:
            return
        yield from self.SudoAccepts("feather", "feather2")
        if self.failure is not None:
            return
        steps = yield from self.SettingsAdminSession(2)
        if self.failure is not None:
            return
        self.CheckBarZone(steps[max(steps)])

    def CheckBarZone(self, dump):
        if SETTINGS_ADMIN_BAR.encode() not in dump:
            self.failure = f"the bar's clock is not {SETTINGS_ADMIN_BAR}"

    def DumpSteps(self, run):
        return [
            number
            for number, line in enumerate(SETTINGS_ADMIN_SCRIPTS[run], 1)
            if line == "dump"
        ]

    def SettingsAdminSession(self, run):
        """Runs script `run` in its own desktop, returns what each step
        printed, and leaves the shell at its prompt."""
        script = SETTINGS_ADMIN_SCRIPTS[run]
        mark = len(self.out)
        yield from self.StartCompositor(run)
        if self.failure is not None:
            return {}
        yield from self.Until(
            mark,
            "the Settings window",
            lambda scene: self.Frame(scene, "Settings") is not None,
        )
        self.stage = f"script {run} of Settings' administrator rows"
        steps = {}
        for number, line in enumerate(script, 1):
            while True:
                text, code = Segment(self.out[mark:], number)
                if code is not None:
                    break
                yield
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({line}) exited with {code}"
                )
                return steps
            steps[number] = text
        for number in self.DumpSteps(run):
            if b"Not changed" in steps[number]:
                self.failure = f"uitest step {number} shows Not changed"
                return steps
        closed = len(self.out)
        self.SuperKey("w")
        yield from self.Until(
            closed,
            "the Settings window closed",
            lambda scene: self.Frame(scene, "Settings") is None,
        )
        self.stage = "the shell again"
        mark = len(self.out)
        self.Type(b"\x03")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield
        self.shell_from = mark
        return steps

    def Serial(self, line):
        """Types a line at the prompt and returns the output up to the next."""
        self.stage = f"'{line}' on the serial console"
        mark = len(self.out)
        self.Type(line.encode() + b"\n")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield
        self.shell_from = mark
        return self.out[mark:]

    def SudoAccepts(self, password, refused):
        # `sudo -S` reads no ticket, so each line tests the password itself.
        yield from self.Serial("su feather")
        accepted = yield from self.Serial(f"echo {password} | sudo -S id")
        rejected = yield from self.Serial(f"echo {refused} | sudo -S id")
        yield from self.Serial("exit")
        if b"uid=0(root)" not in accepted or b"exit status" in accepted:
            self.failure = f"sudo did not accept the password {password}"
        elif b"sudo: wrong password" not in rejected:
            self.failure = f"sudo did not refuse the password {refused}"

    def PortalMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            f"write {PORTAL_SEED} portal-seed",
            f"chown 1000 {PORTAL_SEED}",
            "echo name=Portal Test > /tmp/apps/portaltest.app",
            "echo command=/system/portaltest >> /tmp/apps/portaltest.app",
            "echo confined=yes >> /tmp/apps/portaltest.app",
            f'echo "{PORTAL_SCRIPT[0]}" > {PORTAL_SCRIPT_PATH}',
            *(
                f'echo "{line}" >> {PORTAL_SCRIPT_PATH}'
                for line in PORTAL_SCRIPT[1:]
            ),
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Portal Test window",
            lambda scene: self.Frame(scene, "Portal Test") is not None,
        )
        self.stage = "the script that opens and saves through the portal"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while Segment(self.out, len(PORTAL_SCRIPT))[1] is None:
            yield
        self.failure = self.PortalChecked()

    def DeliverMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = ["mkdir /tmp/apps", *ICON_VIEW_SETUP]
        for name, text in zip("ab", DELIVER_TEXTS):
            path = f"{HOME}/deliver-{name}.txt"
            lines += [f"write {path} {text}", f"chown 1000 {path}"]
        lines += [
            f"cp /system/apps/{app}.app /tmp/apps/{app}.app"
            for app in ("files", "notes", "viewer")
        ]
        lines.append(f'echo "{DELIVER_SCRIPT[0]}" > {DELIVER_SCRIPT_PATH}')
        lines += [
            f'echo "{line}" >> {DELIVER_SCRIPT_PATH}'
            for line in DELIVER_SCRIPT[1:]
        ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Files window",
            lambda scene: self.Frame(scene, "Files") is not None,
        )
        self.stage = "the script that opens documents from Files"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while Segment(self.out, len(DELIVER_SCRIPT))[1] is None:
            yield
        for number, step in enumerate(DELIVER_SCRIPT, 1):
            text, code = Segment(self.out, number)
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({step}) exited with {code}: "
                    f"{text!r}"
                )
                return
        frames = [frame["title"] for frame in self.SceneOf(0).frames]
        for title in ("Notes", DELIVER_PICTURE):
            if frames.count(title) != 2:
                self.failure = f"not two windows titled {title}: {frames}"
                return
        if not self.Focused(self.SceneOf(0), DELIVER_PICTURE):
            self.failure = f"the delivered window has no focus: {frames}"
            return
        # One grant each: the second document started no second process.
        for app in (b"notes", b"viewer"):
            count = len(
                re.findall(
                    rb"compositor: grant process .* app " + app, self.out
                )
            )
            if count != 1:
                self.failure = f"{count} processes of {app!r} were granted"
                return
        # A launched document is titled with its name, not "Untitled", at a
        # fresh start and in a running Notes.
        fresh = Segment(self.out, DELIVER_FRESH_DUMP)[0]
        if b"deliver-a.txt" not in fresh:
            self.failure = f"the launched Notes window has no name: {fresh!r}"
            return
        opened = Segment(self.out, DELIVER_NOTES_DUMP)[0]
        for text in DELIVER_TEXTS:
            if text.encode() not in opened:
                self.failure = f"no Notes window shows {text}"
        for name in (b"deliver-a.txt", b"deliver-b.txt"):
            if name not in opened:
                self.failure = f"no Notes window is named {name!r}"

    def FilesNewMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        path = f"{HOME}/filesnew.txt"
        lines = [
            "mkdir /tmp/apps",
            f"write {path} x",
            f"chown 1000 {path}",
            "cp /system/apps/files.app /tmp/apps/files.app",
            f'echo "{FILESNEW_SCRIPT[0]}" > {FILESNEW_SCRIPT_PATH}',
        ]
        lines += [
            f'echo "{line}" >> {FILESNEW_SCRIPT_PATH}'
            for line in FILESNEW_SCRIPT[1:]
        ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Files window",
            lambda scene: self.Frame(scene, "Files") is not None,
        )
        self.stage = "the script that opens a second Files window"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while Segment(self.out, len(FILESNEW_SCRIPT))[1] is None:
            yield
        for number, step in enumerate(FILESNEW_SCRIPT, 1):
            text, code = Segment(self.out, number)
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({step}) exited with {code}: "
                    f"{text!r}"
                )
                return
        frames = [frame["title"] for frame in self.SceneOf(0).frames]
        if frames.count("Files") != 2:
            self.failure = f"not two windows titled Files: {frames}"
            return
        count = len(
            re.findall(rb"compositor: grant process .* app files", self.out)
        )
        if count != 1:
            self.failure = f"{count} processes of Files were granted"

    def ScriptStopped(self, script, tolerated=()):
        """A script's last step has exited, or an earlier one failed (the
        script goes on after a failure, and a wait then never ends while the
        compositor's time stands still)."""
        for number in range(1, len(script) + 1):
            code = Segment(self.out, number)[1]
            if code is None:
                return False
            if code != 0 and number not in tolerated:
                return True
        return True

    def FilesListMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = ["mkdir /tmp/apps", *ICON_VIEW_SETUP]
        for name, text in FILESLIST_FILES:
            path = f"{HOME}/{name}"
            lines += [f"write {path} {text}", f"chown 1000 {path}"]
        lines.append("cp /system/apps/files.app /tmp/apps/files.app")
        lines.append(f'echo "{FILESLIST_SCRIPT[0]}" > {FILESLIST_SCRIPT_PATH}')
        lines += [
            f'echo "{line}" >> {FILESLIST_SCRIPT_PATH}'
            for line in FILESLIST_SCRIPT[1:]
        ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Files window",
            lambda scene: self.Frame(scene, "Files") is not None,
        )
        self.stage = "the script that shows Files as a list sorted by size"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while not self.ScriptStopped(FILESLIST_SCRIPT):
            yield
        for number, step in enumerate(FILESLIST_SCRIPT, 1):
            text, code = Segment(self.out, number)
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({step}) exited with {code}: "
                    f"{text!r}"
                )
                return
        big, small = (name.encode() for name, _ in FILESLIST_FILES)
        for number, first, second, order in zip(
            FILESLIST_DUMPS,
            (big, small, big),
            (small, big, small),
            ("name", "size", "name by Sort By"),
        ):
            dump = Segment(self.out, number)[0]
            if b'Table "Files"' not in dump:
                self.failure = f"Files shows no list: {dump!r}"
                return
            at = (dump.find(first), dump.find(second))
            if -1 in at or at[0] > at[1]:
                self.failure = f"the list is not sorted by {order}: {dump!r}"
                return

    def SettingsNavMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = [
            "mkdir /tmp/apps",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo flags=single >> /tmp/apps/settings.app",
            f'echo "{SETTINGSNAV_SCRIPT[0]}" > {SETTINGSNAV_SCRIPT_PATH}',
        ]
        lines += [
            f'echo "{line}" >> {SETTINGSNAV_SCRIPT_PATH}'
            for line in SETTINGSNAV_SCRIPT[1:]
        ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Settings window",
            lambda scene: self.Frame(scene, "Settings") is not None,
        )
        self.stage = "the script that pushes and pops Settings panes"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while not self.ScriptStopped(SETTINGSNAV_SCRIPT):
            yield
        for number, step in enumerate(SETTINGSNAV_SCRIPT, 1):
            text, code = Segment(self.out, number)
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({step}) exited with {code}: "
                    f"{text!r}"
                )
                return
        back = f'Button "{SETTINGSNAV_BACK}"'.encode()
        pushed, *popped = (
            Segment(self.out, number)[0] for number in SETTINGSNAV_DUMPS
        )
        if back not in pushed or b'ListItem "Display"' in pushed:
            self.failure = f"Appearance was not pushed: {pushed!r}"
            return
        for how, dump in zip(("its button", "Go > Back", "Escape"), popped):
            if back in dump or b'ListItem "Appearance"' not in dump:
                self.failure = f"{how} did not pop the pane: {dump!r}"
                return

    def SettingsDisplayMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = [
            "mkdir /tmp/apps",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo flags=single >> /tmp/apps/settings.app",
            f'echo "{SETTINGSDISPLAY_SCRIPT[0]}" '
            f"> {SETTINGSDISPLAY_SCRIPT_PATH}",
        ]
        lines += [
            f'echo "{line}" >> {SETTINGSDISPLAY_SCRIPT_PATH}'
            for line in SETTINGSDISPLAY_SCRIPT[1:]
        ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Settings window",
            lambda scene: self.Frame(scene, "Settings") is not None,
        )
        self.stage = "the script that opens the Display pane"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while not self.ScriptStopped(SETTINGSDISPLAY_SCRIPT):
            yield
        for number, step in enumerate(SETTINGSDISPLAY_SCRIPT, 1):
            text, code = Segment(self.out, number)
            if code != 0:
                self.failure = (
                    f"uitest step {number} ({step}) exited with {code}: "
                    f"{text!r}"
                )
                return
        dump = Segment(self.out, len(SETTINGSDISPLAY_SCRIPT))[0]
        apply = SETTINGSDISPLAY_APPLY.search(dump)
        if apply is None:
            self.failure = f"the dump has no Apply button: {dump!r}"
            return
        if getattr(self.args, "display_device", "default") == "virtio-gpu":
            if SETTINGSDISPLAY_NOTE in dump:
                self.failure = (
                    "the resolution row is disabled on a display that "
                    f"changes size: {dump!r}"
                )
            return
        enabled = b"Enabled" in apply.group(1)
        if enabled or SETTINGSDISPLAY_NOTE not in dump:
            self.failure = (
                "the resolution row is not disabled with its note on a "
                f"one-mode display: {apply.group(0)!r}"
            )

    def SettingsModeMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        script = SETTINGSMODE_SCRIPTS[self.apps_part]
        lines = [
            "mkdir /tmp/apps",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo flags=single >> /tmp/apps/settings.app",
            f'echo "{script[0]}" > {SETTINGSMODE_SCRIPT_PATH}',
        ]
        lines += [
            f'echo "{line}" >> {SETTINGSMODE_SCRIPT_PATH}'
            for line in script[1:]
        ]
        for line in lines:
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Settings window",
            lambda scene: self.Frame(scene, "Settings") is not None,
        )
        self.stage = "the script that drives the resolution row"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        keyed = self.apps_part != "settings-mode-keep"
        waiting = 1 + next(
            index
            for index, line in enumerate(script)
            if line.startswith("wait Label")
        )
        while not self.ScriptStopped(script, (waiting,)):
            # The dialog is the guarded Display window, which refuses
            # uitest's input: the answer is typed on the keyboard while the
            # script waits for the pane's note.
            if not keyed and Step(waiting).search(self.out) is not None:
                yield from self.Wait(0.5, "the Keep dialog on the screen")
                for key in SETTINGSMODE_KEEP_KEYS:
                    self.Tap(*key)
                    yield from self.Wait(0.2, "the next key")
                keyed = True
            yield
        for number, step in enumerate(script, 1):
            text, code = Segment(self.out, number)
            # The note wait can end while the dialog is closing, with the
            # tree changing under uitest's printout (exit 2); the dump and
            # the compositor's log are the checks.
            if code != 0 and number != waiting:
                self.failure = (
                    f"uitest step {number} ({step}) exited with {code}: "
                    f"{text!r}"
                )
                return
        self.failure = self.SettingsModeChecked(mark, script)

    def SettingsModeChecked(self, mark, script):
        """The kernel's mode, seen as the compositor's Resized events in its
        log and as the size of QEMU's screendump, is the one the run ends
        in, and the pane says so."""
        sizes = tuple(
            (int(width), int(height))
            for width, height in re.findall(
                rb"compositor: resized (\d+)x(\d+)", self.out[mark:]
            )
        )
        wanted = SETTINGSMODE_RESIZED[self.apps_part]
        if sizes != wanted:
            return f"the compositor resized to {sizes}, expected {wanted}"
        dump = Segment(self.out, len(script))[0]
        final = wanted[-1]
        if f"{final[0]} x {final[1]}".encode() not in dump:
            return f"the pane does not show {final}: {dump!r}"
        self.width, self.height = final
        try:
            return self.Dump(lambda pixels: None)
        except (OSError, RuntimeError, ValueError) as e:
            return f"the screen is not {final[0]}x{final[1]}: {e}"

    def FullAccessMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "echo name=Portal Test > /tmp/apps/portaltest.app",
            "echo command=/system/portaltest >> /tmp/apps/portaltest.app",
            "echo confined=yes >> /tmp/apps/portaltest.app",
            f'echo "{FULLACCESS_SCRIPT[0]}" > {FULLACCESS_SCRIPT_PATH}',
            *(
                f'echo "{line}" >> {FULLACCESS_SCRIPT_PATH}'
                for line in FULLACCESS_SCRIPT[1:]
            ),
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Portal Test window",
            lambda scene: self.Frame(scene, "Portal Test") is not None,
        )
        self.stage = (
            "the script that tries to answer the Full Disk Access dialog"
        )
        self.stage_limit = FULLACCESS_SECONDS
        while Segment(self.out, len(FULLACCESS_SCRIPT))[1] is None:
            yield
        self.failure = self.FullAccessChecked()

    def FullAccessChecked(self):
        steps = {
            number: Segment(self.out, number)
            for number in range(1, len(FULLACCESS_SCRIPT) + 1)
        }
        refused = (FULLACCESS_ACTION, FULLACCESS_CLICK, FULLACCESS_KEY)
        for number, (_text, code) in steps.items():
            if (code != 0) != (number in refused):
                return (
                    f"uitest step {number} ({FULLACCESS_SCRIPT[number - 1]}) "
                    f"exited with {code}"
                )
        if b"wants Full Disk Access" not in steps[FULLACCESS_DUMP][0]:
            return "the portal showed no Full Disk Access dialog"
        if b"Portal Test" not in steps[FULLACCESS_DUMP][0]:
            return "the dialog did not name the app from its entry"
        if b"refused" not in steps[FULLACCESS_ACTION][0]:
            return "the accessibility action was not refused"
        for number in (FULLACCESS_CLICK, FULLACCESS_KEY):
            if b"Full Disk Access dialog" not in steps[number][0]:
                return f"step {number}'s injected input was not refused"
        return None

    def FullAccessCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            grants = Debugfs(debugfs, str(volume), "cat /etc/grants/1000")
        if b"portaltest" in grants:
            return f"/etc/grants/1000 names portaltest: {grants!r}"
        return None

    def GrantsMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        lines = ["mkdir /tmp/apps", "write /tmp/shared shared"]
        for folder in (
            "Downloads",
            "Projects",
            "Documents",
            "Library",
            "Library/other",
            "Library/grantprobe",
        ):
            lines += [f"mkdir {HOME}/{folder}", f"chown 1000 {HOME}/{folder}"]
        for path in (
            "Downloads/d.txt",
            "Projects/p.txt",
            "Documents/x.txt",
            "Library/other/secret",
        ):
            lines += [f"write {HOME}/{path} x", f"chown 1000 {HOME}/{path}"]
        lines += [
            f"ln -s {HOME}/Library/other {HOME}/Projects/link",
            f"ln -s {HOME}/Library/other {HOME}/Linked",
            "mkdir /etc/grants",
            f'echo "grantprobe folder rw {HOME}/Projects" > /etc/grants/1000',
            f'echo "grantprobe folder r {HOME}/Linked" >> /etc/grants/1000',
            'echo "grantprobe full r" >> /etc/grants/1000',
            f'echo "{GRANTS_PROBES[0][0]} {GRANTS_PROBES[0][1]}"'
            f" > {GRANTS_DIR}/probes",
            *(
                f'echo "{op} {path}" >> {GRANTS_DIR}/probes'
                for op, path, _ in GRANTS_PROBES[1:]
            ),
            f"chown 1000 {GRANTS_DIR}/probes",
            "echo name=Grant Probe > /tmp/apps/grantprobe.app",
            f"echo command=/system/grantprobe {GRANTS_DIR}"
            " >> /tmp/apps/grantprobe.app",
            "echo confined=yes >> /tmp/apps/grantprobe.app",
            "echo flags=files >> /tmp/apps/grantprobe.app",
        ]
        for line in lines:
            yield from self.Shell(line)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        self.stage = "the probe running as a confined app"
        until = time.monotonic() + GRANTS_SECONDS
        while time.monotonic() < until:
            yield
        mark = len(self.out)
        self.Type(b"\x03")
        while SHELL_PROMPT.search(self.out, mark) is None:
            yield
        self.stage = "reading the probe's result"
        mark = len(self.out)
        self.Type(f"cat {GRANTS_DIR}/result\n".encode())
        while b"grantprobe done" not in self.out[mark:]:
            yield
        self.failure = self.GrantsChecked(self.out[mark:])

    def GrantsChecked(self, text):
        for op, path, expected in GRANTS_PROBES:
            if f"{op} {path} {expected}".encode() not in text:
                return f"the confined {op} of {path} did not give {expected}"
        return None

    def PortalDropMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            f"write {PORTALDROP_SEED} drop-seed",
            f"chown 1000 {PORTALDROP_SEED}",
            "echo name=Portal Test > /tmp/apps/portaltest.app",
            "echo command=/system/portaltest --drop "
            f"{PORTALDROP_LOG} >> /tmp/apps/portaltest.app",
            "echo confined=yes >> /tmp/apps/portaltest.app",
            "echo name=Drag Test > /tmp/apps/dragtest.app",
            "echo command=/system/dragtest --file "
            f"{PORTALDROP_SEED} >> /tmp/apps/dragtest.app",
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        scene = yield from self.Until(
            mark,
            "the Portal Test and Drag test windows",
            lambda scene: (
                self.Frame(scene, "Portal Test") is not None
                and self.Frame(scene, "Drag test") is not None
            ),
        )
        frames = scene.frames
        # The click leaves Drag test on top, so the target must lie outside it.
        # The programs map in either order: when Drag test maps last it has the
        # focus and may lie wholly inside the other's rectangle.
        source = self.FreePoint(frames, "Drag test", 0, on_top=True)
        target = self.FreePoint(frames, "Portal Test", 60, left_inset=20)
        if source is None or target is None:
            self.failure = f"no free place to drag from or to in {frames}"
            return
        self.stage = "the file drag onto the confined app"
        self.stage_limit = PORTALDROP_SECONDS
        # The first click only brings the window forward.
        self.Click(source)
        time.sleep(1)
        self.Hold(source)
        self.Move((source[0] + 20, source[1]))
        self.Move(((source[0] + target[0]) // 2, (source[1] + target[1]) // 2))
        self.Move(target)
        time.sleep(SETTLE_SECONDS)
        self.Drop()
        time.sleep(PORTALDROP_WAIT_SECONDS)

    def FreePoint(self, frames, title, top, on_top=False, left_inset=10):
        """A point of the content of `title`'s window, `top` pixels below
        its top at least, that no other window covers."""
        index = next(
            (at for at, frame in enumerate(frames) if frame["title"] == title),
            None,
        )
        if index is None:
            return None
        frame = frames[index]
        above = frames[:index] + frames[index + 1 :]
        if on_top and "focused" in frame["flags"].split(","):
            above = []
        left = frame["x"] + BORDER + left_inset
        right = frame["x"] + frame["w"] - BORDER - 10
        first = frame["y"] + BORDER + TITLE_BAR + top + 10
        last = frame["y"] + frame["h"] - BORDER - 10
        for y in range(first, last, 10):
            for x in range(left, right, 10):
                if not any(
                    other["x"] <= x < other["x"] + other["w"]
                    and other["y"] <= y < other["y"] + other["h"]
                    for other in above
                ):
                    return (x, y)
        return None

    def PortalDropCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            out = Debugfs(debugfs, str(volume), f"cat {PORTALDROP_LOG}") or b""
        for line in PORTALDROP_LINES:
            if line not in out:
                return f"no {line.decode()!r}"
        for told in re.findall(rb"portaltest: [^\r\n]*", out):
            if PORTALDROP_SEED.encode() in told or b"drop.txt" in told:
                return "the confined app was told the path"
        if b"granted" in out:
            return "the portal gave a drop twice or one never made"
        return None

    def PortalNotesMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            f"write {PORTAL_SEED} portal-seed",
            f"chown 1000 {PORTAL_SEED}",
            "cp /system/apps/notes.app /tmp/apps/notes.app",
            f'echo "{PORTALNOTES_SCRIPT[0]}" > {PORTALNOTES_SCRIPT_PATH}',
            *(
                f'echo "{line}" >> {PORTALNOTES_SCRIPT_PATH}'
                for line in PORTALNOTES_SCRIPT[1:]
            ),
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Notes window",
            lambda scene: self.Frame(scene, "Notes") is not None,
        )
        self.stage = "the script that opens and saves Notes through the portal"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while Segment(self.out, len(PORTALNOTES_SCRIPT))[1] is None:
            yield
        self.failure = self.PortalNotesChecked()

    def CodeFolderMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "cp /system/apps/code.app /tmp/apps/code.app",
            f'echo "{CODEFOLDER_SCRIPT[0]}" > {CODEFOLDER_SCRIPT_PATH}',
            *(
                f'echo "{line}" >> {CODEFOLDER_SCRIPT_PATH}'
                for line in CODEFOLDER_SCRIPT[1:]
            ),
        ):
            yield from self.Shell(line)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        self.stage = "the script that opens a folder in Code"
        self.stage_limit = PORTAL_SCRIPT_SECONDS
        while Segment(self.out, len(CODEFOLDER_SCRIPT))[1] is None:
            yield
        self.failure = self.CodeFolderChecked()

    def CodeFolderChecked(self):
        for number in range(1, len(CODEFOLDER_SCRIPT) + 1):
            _text, code = Segment(self.out, number)
            if code != 0:
                return (
                    f"uitest step {number} ({CODEFOLDER_SCRIPT[number - 1]})"
                    f" exited with {code}"
                )
        chooser = Segment(self.out, CODEFOLDER_CHOOSER)[0]
        if b"Choose" not in chooser:
            return "Code showed no folder chooser"
        opened = Segment(self.out, CODEFOLDER_OPENED)[0]
        if b"Choose" in opened:
            return "the folder chooser stayed after Choose"
        return None

    def PortalNotesChecked(self):
        for number in range(1, len(PORTALNOTES_SCRIPT) + 1):
            _text, code = Segment(self.out, number)
            if code != 0:
                return (
                    f"uitest step {number} ({PORTALNOTES_SCRIPT[number - 1]})"
                    f" exited with {code}"
                )
        if b"portal-seed" not in Segment(self.out, PORTALNOTES_OPENED)[0]:
            return "Notes did not show the file the portal opened"
        if PORTAL_TEXT.encode() not in Segment(self.out, PORTALNOTES_SAVED)[0]:
            return "Notes did not show the text that was saved"
        return None

    def PortalChecked(self):
        steps = {}
        for number in range(1, len(PORTAL_SCRIPT) + 1):
            steps[number] = Segment(self.out, number)
        for number, (_text, code) in steps.items():
            if code != 0:
                return (
                    f"uitest step {number} ({PORTAL_SCRIPT[number - 1]}) "
                    f"exited with {code}"
                )
        if b"That folder cannot be opened." not in steps[PORTAL_REFUSED][0]:
            return "the dialog did not refuse ~/Library"
        if b"open: open.txt 12" not in steps[PORTAL_OPENED][0]:
            return "the app did not get the file that was picked"
        if b"save: open.txt done" not in steps[PORTAL_WRITTEN][0]:
            return "the opened file was not saved through its grant"
        if b"escape" in steps[PORTAL_NAMING][0]:
            return "the save dialog took a name with a slash from the app"
        if b"save: saved.txt done" not in steps[PORTAL_DONE][0]:
            return "the named file was not saved through its grant"
        return None

    def PortalCheck(self, paths=(PORTAL_SEED, PORTAL_SAVED)):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            found = {
                path: Debugfs(debugfs, str(volume), f"cat {path}")
                for path in paths
            }
        for path, content in found.items():
            if content != PORTAL_TEXT.encode():
                return f"{path} holds {content!r}, not {PORTAL_TEXT!r}"
        return None

    def TasksChecked(self):
        steps = {}
        for number in range(1, len(TASKS_SCRIPT) + 1):
            steps[number] = Segment(self.out, number)
        for number, (_text, code) in steps.items():
            if code != 0:
                return (
                    f"uitest step {number} ({TASKS_SCRIPT[number - 1]}) "
                    f"exited with {code}"
                )
        rows = re.findall(rb'Row "([^"]*)"', steps[TASKS_LISTED][0])
        if b"threads" not in rows[:3]:
            return f"the busy program is not among the top rows: {rows[:5]}"
        root = steps[TASKS_ROOT][0]
        if b"Owned by root." not in root:
            return "the compositor's row was not refused as owned by root"
        if re.search(rb'Button "End Task" \{[^}]*Enabled', root):
            return "End Task was enabled for a row of root"
        asked = steps[TASKS_ASKED][0]
        if b'Dialog "End \\"threads\\"?"' not in asked:
            return "End Task did not ask before ending the busy program"
        if b'Row "threads"' in steps[TASKS_ENDED][0]:
            return "the busy program is still listed after End Task"
        return None

    def SettingsMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo flags=single >> /tmp/apps/settings.app",
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Settings window",
            lambda scene: self.Frame(scene, "Settings") is not None,
        )
        time.sleep(2)
        yield from self.Switch("Settings")
        # Tab focuses the search field, and "appear" then Return opens the
        # first match, Appearance; there the second Tab reaches the mode,
        # which Right moves to Light.
        self.Tap("tab")
        time.sleep(0.5)
        self.TypeLine("appear")
        time.sleep(1.5)
        for key in ("tab", "tab", "right"):
            self.Tap(key)
            time.sleep(0.5)
        # SettingsCheck reads the file the shell writes from the disk.
        yield from self.Wait(SETTLE_SECONDS, "the settings file written")
        failure = self.Dump(
            lambda pixels: self.WindowIsLight(pixels, WINDOW_PROBE)
        )
        if failure is not None:
            self.failure = f"Settings, mode Light: {failure}"
            return
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Until(
            mark,
            "the Settings window closed",
            lambda scene: self.Frame(scene, "Settings") is None,
        )
        mark = len(self.out)
        self.SuperKey("comma")
        yield from self.Until(
            mark,
            "Super+, opened Settings again",
            lambda scene: self.Frame(scene, "Settings") is not None,
        )
        time.sleep(SETTLE_SECONDS)

    def SettingsMoreMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo flags=single >> /tmp/apps/settings.app",
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Settings window",
            lambda scene: self.Frame(scene, "Settings") is not None,
        )
        time.sleep(2)
        yield from self.Switch("Settings")
        # Each row is reached by search: the pane opens with only the rows
        # that match, so the first Tab is the way back and the second the row.
        for index, (query, keys) in enumerate(SETTINGS_MORE_ROWS):
            if index > 0:
                mark = len(self.out)
                self.SuperKey("comma")
                yield from self.Until(
                    mark,
                    "Super+, opened Settings",
                    lambda scene: self.Frame(scene, "Settings") is not None,
                )
                time.sleep(2)
                yield from self.Switch("Settings")
            self.Tap("tab")
            time.sleep(0.5)
            self.TypeLine(query)
            time.sleep(1.5)
            for key in keys:
                self.Tap(key)
                time.sleep(0.5)
            yield from self.Wait(SETTLE_SECONDS, f"{query} applied")
            if index < len(SETTINGS_MORE_ROWS) - 1:
                mark = len(self.out)
                self.SuperKey("w")
                yield from self.Until(
                    mark,
                    "the Settings window closed",
                    lambda scene: self.Frame(scene, "Settings") is None,
                )

    def SettingsMoreCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            conf = Debugfs(debugfs, str(volume), SETTINGS_FILE).decode()
        lines = conf.split("\n")
        for line in SETTINGS_MORE_LINES:
            if line not in lines:
                return f"{SETTINGS_FILE} does not hold {line}: {conf!r}"
        return None

    def TogetherMain(self):
        self.stage = "waiting for the keyboard and the tablet"
        while b'"QEMU USB Tablet" hid' not in self.out:
            yield
        self.shell_from = 0
        for line in (
            "mkdir /tmp/apps",
            "echo name=Terminal > /tmp/apps/terminal.app",
            f"echo command=/system/terminal --log {TERM_LOGS[0]}"
            " >> /tmp/apps/terminal.app",
            "echo name=Files > /tmp/apps/files.app",
            f"echo command=/system/files {HOME} >> /tmp/apps/files.app",
            "echo name=Settings > /tmp/apps/settings.app",
            "echo command=/system/settings >> /tmp/apps/settings.app",
            "echo role=settings >> /tmp/apps/settings.app",
            "echo flags=single >> /tmp/apps/settings.app",
        ):
            yield from self.Shell(line)
        mark = len(self.out)
        yield from self.StartCompositor(0)
        if self.failure is not None:
            return
        yield from self.Until(
            mark,
            "the Terminal, Files and Settings windows",
            lambda scene: (
                {frame["title"] for frame in scene.frames}
                >= {"Terminal", "Files", "Settings"}
            ),
        )
        yield from self.Wait(4, "after the windows opened")
        yield from self.Raise("Terminal")
        self.TypeLine("echo marker1")
        yield from self.Wait(3, "after echo")
        self.TypeLine("cat /dev/random")
        yield from self.Wait(
            TOGETHER_FLOOD_SECONDS, "the cat of /dev/random running"
        )
        # The random bytes may have set the window's title, so the Terminal
        # is the window that is neither of the others.
        mark = len(self.out)
        self.SuperKey("w")
        yield from self.Wait(3, "the question about the running program")
        if len(self.SceneOf(0).frames) != 3:
            self.failure = "Close ended a Terminal running cat unasked"
            return
        self.Tap("ret")
        yield from self.Until(
            mark,
            "the flooded Terminal closed",
            lambda scene: (
                {frame["title"] for frame in scene.frames}
                == {"Files", "Settings"}
            ),
        )
        yield from self.Raise("Settings")
        for key in ("tab", "right", "ret"):
            self.Tap(key)
            time.sleep(0.5)
        time.sleep(1)
        for key in ("tab", "tab"):
            self.Tap(key)
            time.sleep(0.5)
        shell = int(STARTED_SHELL.findall(self.out)[-1])
        mark = len(self.out)
        self.SuperKey("f11")
        yield from self.Told(
            mark,
            f"desktop: process {shell} ended with",
            "the shell killed under Settings ended",
        )
        # Asked while there is no shell, or one that is not attached yet:
        # Settings asks again until the new one answers.
        self.Tap("right")
        # TogetherCheck reads from the disk that the new shell saved the mode.
        yield from self.Told(
            mark, "desktop: started shell", "the shell started again"
        )
        yield from self.Wait(SETTLE_SECONDS, "the new shell saving the mode")
        scene = self.SceneOf(0)
        frame = self.Frame(scene, "Settings")
        if frame is None:
            self.failure = "Settings did not outlive the shell"
            return
        probe = (
            frame["x"] + frame["w"] - WINDOW_INSET,
            frame["y"] + frame["h"] - WINDOW_INSET,
        )
        time.sleep(2)
        failure = self.Dump(lambda pixels: self.WindowIsLight(pixels, probe))
        if failure is not None:
            self.failure = f"Settings after the shell's end: {failure}"
            return
        yield from self.Raise("Files")
        self.NewFolder(KEPT)
        for title in ("Files", "Settings"):
            yield from self.Raise(title)
            mark = len(self.out)
            self.SuperKey("w")
            yield from self.Until(
                mark,
                f"the {title} window closed",
                lambda scene, title=title: self.Frame(scene, title) is None,
            )

    def Raise(self, title):
        """Super+Tab as many times as `title`'s window is deep in the stack,
        which is the order of use."""
        scene = self.SceneOf(0)
        if not self.Focused(scene, title):
            titles = [frame["title"] for frame in scene.frames]
            if title in titles:
                depth = len(titles) - 1 - titles.index(title)
            else:
                depth = len(titles) - 1
            mark = len(self.out)
            self.Chord((SUPER_KEY, True))
            for _ in range(depth):
                time.sleep(0.5)
                self.Tap("tab")
            time.sleep(0.5)
            self.Chord((SUPER_KEY, False))
            yield from self.Until(
                mark,
                f"{title} with the focus",
                lambda s: self.Focused(s, title),
            )
        time.sleep(1)

    def TogetherCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            home = Debugfs(debugfs, str(volume), f"ls -p {HOME}").decode()
            conf = Debugfs(debugfs, str(volume), SETTINGS_FILE).decode()
            log = Debugfs(debugfs, str(volume), f"cat {TERM_LOGS[0]}").decode(
                errors="replace"
            )
            clean = E2fsck(str(volume))
        if clean is not None:
            return clean
        if "marker1" not in log.split("\n"):
            return f"{TERM_LOGS[0]} lacks marker1: {log[-600:]!r}"
        if "theme.mode=light" not in conf.split("\n"):
            return f"{SETTINGS_FILE} does not hold theme.mode=light: {conf!r}"
        if f"/{KEPT}/" not in home:
            return f"{HOME} lacks {KEPT}: {home!r}"
        return None

    def Switch(self, title):
        """Gives `title`'s window the keyboard with Super+Tab: the windows
        cover each other, so no click can be counted on."""
        scene = self.SceneOf(0)
        if scene is None or not self.Focused(scene, title):
            mark = len(self.out)
            self.SuperKey("tab")
            yield from self.Until(
                mark,
                f"{title} with the focus",
                lambda s: self.Focused(s, title),
            )
        time.sleep(1)

    def WindowIsLight(self, pixels, probe):
        """The window's background, inside it and clear of the rows, is light
        once the mode is Light (it is dark in Dusk)."""
        color = PixelAt(pixels, probe[0], probe[1], self.width)
        channels = (color >> 16, (color >> 8) & 255, color & 255)
        if sum(channels) // 3 < LIGHT_MINIMUM:
            return f"the window's pixel is {color:06X}, not light"
        return None

    def SettingsCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            conf = Debugfs(debugfs, str(volume), SETTINGS_FILE).decode()
        if "theme.mode=light" not in conf.split("\n"):
            return f"{SETTINGS_FILE} does not hold theme.mode=light: {conf!r}"
        return None

    def SettingsAdminCheck(self):
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            text = Debugfs(debugfs, str(volume), "cat /etc/resolv.conf")
            zone = Debugfs(debugfs, str(volume), "cat /etc/timezone")
        servers = [
            line
            for line in text.decode(errors="replace").split("\n")
            if line.startswith("nameserver")
        ]
        if zone != f"{SETTINGS_ADMIN_ZONE}\n".encode():
            return f"/etc/timezone holds {zone!r}"
        if servers != [f"nameserver {SETTINGS_ADMIN_DNS}"]:
            return f"/etc/resolv.conf has the name servers {servers!r}"
        return None

    def Check(self, result):
        problem = super().Check(result)
        if problem is None and self.apps_part == "sound":
            return self.SoundCheck()
        if problem is None and self.apps_part == "together":
            return self.TogetherCheck()
        if problem is None and self.apps_part == "terminal":
            return self.TerminalCheck()
        if problem is None and self.apps_part == "settings":
            return self.SettingsCheck()
        if problem is None and self.apps_part == "settings-more":
            return self.SettingsMoreCheck()
        if problem is None and self.apps_part == "files":
            return self.FilesCheck()
        if problem is None and self.apps_part == "settings-admin":
            return self.SettingsAdminCheck()
        if problem is None and self.apps_part == "files-drag":
            return self.FilesDragCheck()
        if problem is None and self.apps_part == "files-usb":
            return self.FilesUsbCheck()
        if problem is None and self.apps_part == "portal":
            return self.PortalCheck()
        if problem is None and self.apps_part == "portaldrop":
            return self.PortalDropCheck()
        if problem is None and self.apps_part == "portalnotes":
            return self.PortalCheck((PORTAL_SEED,))
        if problem is None and self.apps_part == "fullaccess":
            return self.FullAccessCheck()
        if problem is not None or self.apps_part != "notes":
            return problem
        debugfs = FindE2fsprogs("debugfs")
        e2fsck = FindE2fsprogs("e2fsck")
        if debugfs is None or e2fsck is None:
            return "debugfs not found; install e2fsprogs"
        with tempfile.TemporaryDirectory() as work:
            volume = Path(work) / "root.img"
            volume.write_bytes(
                PartitionBytes(self.args.disk, ROOT_START, FAT16_START)
            )
            subprocess.run([e2fsck, "-fy", str(volume)], capture_output=True)
            found = Debugfs(debugfs, str(volume), f"cat {NOTES_FILE}")
            shown = Debugfs(debugfs, str(volume), f"cat {CALC_LOG}")
        expected = TYPED
        if found != expected.encode():
            return f"{NOTES_FILE} holds {found!r}, not {expected!r}"
        shown = shown.decode(errors="replace").split("\n")
        for result in (KEYS_RESULT, CLICKS_RESULT):
            if result not in shown:
                return f"{CALC_LOG} never showed {result}: {shown!r}"
        return None
