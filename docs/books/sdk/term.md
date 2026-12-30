title: Terminal input and raw mode
lede: termios switches the console to raw input; escape sequences move the cursor and set colours.
chips: termios, cfmakeraw, isatty, tcgetwinsize, SGR

A console program reads and writes descriptors 0 and 1. By default the terminal edits a line for you (canonical mode) and echoes it. A program that wants single keys, such as an editor or a game, switches to raw mode with `termios`. Swift programs use the same functions through `import FeatherLibC`.

## Read single keys

This program prints the bytes of each key until you press `q`. It restores the terminal on the way out.

```swift file=keybytes/main.swift
import FeatherLibC

guard isatty(0) == 1 else {
    fputs("keybytes: standard input is not a terminal\n", stderr)
    exit(1)
}
var saved = termios()
tcgetattr(0, &saved)
var raw = saved
cfmakeraw(&raw)
tcsetattr(0, TCSANOW, &raw)

print("press keys, q quits\r")
var byte: UInt8 = 0
while read(0, &byte, 1) == 1 && byte != UInt8(ascii: "q") {
    print("byte \(byte)\r")
}
tcsetattr(0, TCSANOW, &saved)
```

```cpp file=keybytes/main.cpp
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

int main()
{
    if (!isatty(0))
    {
        fputs("keybytes: standard input is not a terminal\n", stderr);
        return 1;
    }
    termios saved;
    tcgetattr(0, &saved);
    termios raw = saved;
    cfmakeraw(&raw);
    tcsetattr(0, TCSANOW, &raw);

    printf("press keys, q quits\r\n");
    unsigned char byte = 0;
    while (read(0, &byte, 1) == 1 && byte != 'q')
        printf("byte %d\r\n", byte);
    tcsetattr(0, TCSANOW, &saved);
    return 0;
}
```

```text
press keys, q quits
byte 97
byte 27
byte 91
byte 65
```

That output is `a` followed by the Up arrow, which arrives as the three bytes `ESC [ A`. In raw mode `Ctrl+C` is the byte 3 and does not stop the program, so keep a way out. The `keys` program in `/system` shows the key names the shell's own decoder produces.

## What termios does here

- **Effective flags:** `ICANON`, `ECHO` and `ISIG` in `c_lflag`, `ICRNL` in `c_iflag`, and `c_cc[VMIN]` and `c_cc[VTIME]` for raw reads (`VTIME` counts tenths of a second). Everything else `cfmakeraw` clears is accepted and ignored, so `OPOST` stays on: write `\r\n` yourself, as the example does, or put the cursor where you want it.
- **Terminals only:** `tcgetattr` on a pipe or file fails with `ENOTTY`; test with `isatty`. A program started from Code's Run button has `/dev/null` as standard input, so raw mode is not available there; run it in a terminal ([Run, debug and test in Code](topic:run)).
- **Restore:** when the program that changed the settings exits, the console returns to the defaults, so a crash does not leave the shell raw. Restore them yourself on a normal exit and before you stop on `SIGTSTP`.
- **Background:** only the foreground group may change the settings; a background group gets `SIGTTOU` or `SIGTTIN`.
- **UTF-8:** in canonical mode Backspace erases a whole character. In raw mode you receive bytes; assemble the sequences yourself.
- **Wake on output:** `FEATHEROS_WAKE_ON_OUTPUT` in `c_lflag` is FeatherOS's own flag for line editors that must redraw after other output. Most programs never need it.
- **Signals:** Ctrl+C is `SIGINT`, Ctrl+Z is `SIGTSTP`, Ctrl+D is not an end-of-file key yet. `SIGWINCH` is ignored by default and is sent when the terminal's size changes.

## Window size, cursor and colours

`tcgetwinsize(fd, &size)` fills `ws_row` and `ws_col` (the pixel fields are 0). The text console is 80 by 24 without a framebuffer; a new pseudo-terminal is 80 by 24 until its master changes it. The window `Terminal` and the text console both understand these escape sequences, written as `ESC [ ...` (the byte 27, then `[`):

- `H` or `f`: move the cursor (`ESC [ row ; col H`, one-based). `A`, `B`, `C`, `D`: up, down, forward, back. `G`, `d`: a column, a row.
- `J` and `K`: clear the screen or the line (`ESC [ 2 J`, `ESC [ K`). `ESC [ H ESC [ 2 J` is what `clear` sends.
- `s` and `u` (or `ESC 7`, `ESC 8`): save and restore the cursor. `r`: the scroll region.
- `?25 h` and `?25 l`: show and hide the cursor. `?1049 h` and `?1049 l`: the alternate screen, which an editor uses so the shell's text comes back on exit.
- `m`: colours and reverse video (below).

Colours (SGR) are drawn only in the `Terminal` window, which sets `TERM=feather`: `ESC [ 31 m` red text, `ESC [ 42 m` green background, `90` to `97` and `100` to `107` for the bright colours, `39` and `49` the defaults, `7` reverse video, `0` reset. The 256-colour and true-colour forms (`38;5;n`, `38;2;r;g;b`) are read and ignored, and bold and underline are not drawn. On the text console the colour codes are ignored and only reverse video works, so keep it meaningful without colour.

```swift file=colours/main.swift
import FeatherLibC

let colour = isatty(1) == 1
let red = colour ? "\u{1B}[31m" : ""
let reset = colour ? "\u{1B}[0m" : ""
print("\(red)error:\(reset) something failed")
```

```cpp file=colours/main.cpp
#include <stdio.h>
#include <unistd.h>

int main()
{
    const bool colour = isatty(1);
    const char* red = colour ? "\x1b[31m" : "";
    const char* reset = colour ? "\x1b[0m" : "";
    printf("%serror:%s something failed\n", red, reset);
    return 0;
}
```

Test `isatty(1)` before you write escape sequences, so output that goes to a file or a pipe stays plain text.

## Typical errors

- `ENOTTY` from `tcgetattr`: standard input is not a terminal (a pipe, a file, or `/dev/null` under Code's Run).
- The shell prompt is garbled after the program: it stopped before `tcsetattr` restored the settings. The console resets when the process exits, so this lasts only while the program runs.
- Every line staircases to the right in raw mode: `OPOST` is on and you wrote `\n` alone; print `\r\n`.
- Keys arrive in pieces: an arrow key is up to three bytes; read byte by byte and wait a tenth of a second (`VTIME`) to tell a lone Escape from the start of a sequence.
- `EIO` or a stopped process on a terminal read: the program is in a background group; start it in the foreground.

> **Note** There is no key-decoding library in the SDK; the shell's decoder (`key_decoder.h`) is internal to the repository. Decode the sequences you need yourself.
