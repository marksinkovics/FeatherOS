# Documentation viewer (`docs`)

A desktop app that browses "books": folders of Markdown-subset articles under `/system/share/doc/<book>/`. Sources live in `docs/books/<book>/` and `build.sh` copies the whole tree into the initramfs. The first book is `sdk` (how to write FeatherOS apps).

## Book format

`index.txt`: first line `title: <book title>`; then `# <Group title>` lines and `<topic-id> | <Topic title> | <tag>` lines (tag optional: `new` or `soon`). A topic without a `.md` file shows a "Not written yet" stub. Topic ids are lowercase letters, digits and `-`.

`<topic-id>.md`: front matter (`title:`, `lede:`, `chips: a, b, c`) up to the first blank line, then:

- `##` and `###` headings, paragraphs, `-` and `1.` lists (continuation lines indented by a space);
- inline `**bold**`, `*italic*` (drawn as regular text), `` `code` ``, links `[text](topic:<id>)` and `[text](https://...)` (https links are text only);
- fenced code with info string `swift`, `cpp`, `shell` or `text` and an optional `file=<name>`; consecutive `swift` and `cpp` blocks form a run and only the block of the chosen language is shown (a run without it shows what it has); `shell` and `text` always show;
- callouts: a blockquote starting `> **Note**` or `> **Warning**`;
- `{{sample <name>}}`: an "Open this project in Code" button. It copies `/opt/share/samples/<name>` to `/opt/work/<name>` when that is missing, then starts `/system/code /opt/work/<name>`.

Caps (all in `book.h`): index 64 KiB, 1000 topics, 200 groups, article 512 KiB, 4000 blocks, 500 items per list, 64 KiB per code block. An article over a cap is cut and ends with a notice; malformed input never fails.

## App

`docs [--book <name>] [--topic <id>]` (default book `sdk`, first topic). Window "Documentation", connection name `docs`.

- Top bar: book title, "Language:" and a Swift / C++ segmented control. The choice and the open topic are saved in `~/.config/docs/settings`.
- Left: a search box (case-insensitive text match over titles, headings and prose, not code) and the topic list grouped by section.
- A divider (`UI::Divider`, shared with the Code bottom panel) between the tree and the article resizes the tree: minimum 140 px, the article keeps 320 px (also on window resize), double click resets to 248. The width is saved as `side=` in the settings.
- Right: the article in a scroll view (title, lede, chips, blocks). Code blocks are read-only `CodeView`s with a Copy button and a file-name header; they scroll sideways instead of wrapping.
- At 900 px or wider an "On this page" outline column lists the headings and scrolls to them.
- `code`: Help > Developer Documentation starts `docs` through the session (`AskLaunch`).

## Files

`src/user/apps/docs/{book,library,samples,rich_text,view}.{h,cpp}`, `src/user/docs.cpp`, `initramfs/apps/docs.app`. Unit tests `tests/unit/user/apps/docs_*_tests.cpp` (`[docs]`). Smoke: `DOCS_TEST=ON`, `tools/smoke/cases/docs_viewer.py`, matrix case 1000.

## As built, gaps

- No back/forward history, no book switcher, one book per window.
- Prose text cannot be selected (code can); italic is not drawn differently.
- A sample copy that fails half-way is not removed.
- The dev stick stages `usb_projects/hello-*` as `/opt/share/samples`; the normal image has no samples, so the button shows an error there.
