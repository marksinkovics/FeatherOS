# Time zones (M45b F2)

Part of M45's section 1.12 (`docs/design/M45.md`, D52 and D53). This note fixes what the first build does; of the rest of 1.12, `sysconf` is not used: the administrator's dialog runs `timezone`.

## Zone set and size

The names in `zone.tab` (418) plus `UTC`: 419 files of zic's slim form, 268 KB in all, at most 2.5 KB each. `tools/tz/update.py` rebuilds `initramfs/zoneinfo/` by hand from the pinned `tools/tz/tzdata.zi` and `tools/tz/zone.tab` with the host's `zic` (`--check` compares the sums). Staged as `/system/zoneinfo/`; `VERSION` and `SHA256SUMS` beside the files. `zone1970.tab` (the design's choice, 310 zones) was not on hand; `zone.tab` also keeps one name per country-region, which is what a picker wants. No `links` table: the old aliases (`US/Eastern`) are not shipped.

## TZif subset

Version 2 and later only (the version 1 block is skipped by its counts). At most 512 transitions, 64 types, 16 KiB per file, a footer of at most 128 bytes. Every count is checked against the size before anything is indexed; transitions must rise; a type's offset lies within 26 hours; an abbreviation is 3 to 6 characters inside its block. Leap seconds, standard/wall and UT/local flags are skipped. A file that breaks a rule is refused whole and the zone is UTC.

## Rules and conversions

After the last transition, or with none, the footer's POSIX rule decides: `Mm.w.d`, `Jn` and `n` dates, times from -167 to 167 hours, default 02:00; a dst name with no rule takes the US rule. `At(utc)` is a binary search, then the rule. `FromLocal` gives the one instant of a local reading, the earlier of two in a repeated hour unless `tm_isdst` says otherwise, and the instant after a skipped hour (02:30 becomes 03:30). Before 1970 stays unsupported (`EOVERFLOW`), as `gmtime`.

## File and variable

`TZ` is a name (a leading colon allowed; `[A-Za-z0-9_+-/]`, at most 64 bytes, no leading slash, no dot, so never `..`) opened under `/system/zoneinfo/` only, or else a POSIX string. Unset, the first line of `/etc/timezone`; absent or broken, UTC. The zone lives in static storage (about 6 KB), so there is no allocation. `localtime`, `mktime` and `strftime` read `TZ` again when its text changes; `tzset()` also rereads `/etc/timezone`.

## API

`tzset`, `tzname`, `timezone`, `daylight`; `localtime(_r)`, `mktime`, `ctime`; `strftime` `%Z` and `%z` use the zone `tm_isdst` names (POSIX), not `tm_zone`/`tm_gmtoff` (no ABI change to `struct tm`). `date` and `ls -l` print local time. `timezone [list | NAME]` shows, lists or sets `/etc/timezone` (temporary file and `rename`; needs write access to `/etc`, so `sudo`). Kernel, log, ext times, `/proc`, `ntp`, the screenshot time and `httpd` stay UTC.

## Desktop

The bar's clock, the lock screen's clock and the calendar's "today" read `ZoneSeconds` (`desktop/shell/status.cpp`), which calls `tzset` when the minute changes. The greeter's view is `/system` only, so `desktop` adds `/etc/timezone` to it when the file exists. Auto appearance (07:00 to 19:00) and the "Changed" date of Files' properties use the zone too. Settings' Date & Time pane shows the zone, its abbreviation and its offset, and has a search field over the shipped names (at most 8 matches, a space matches `_`; `zone_list.cpp`, shared with `timezone list`). Apply asks the administrator's dialog, which runs `sudo -S timezone NAME` (`Action::ZoneSet`). The shell reads the zone again with the trash poll (5 s, only with the dock or the desk icons; else at the next minute), so the bar follows without a restart. The host tests keep UTC unless `SetHostZone` gives them a zone.

## Tests

Unit: `tests/unit/libc/tz_tests.cpp` (table and footer lookups, both hemispheres, a half-hour and a 45-minute zone, local-to-UTC in a gap and an overlap, POSIX strings good and bad, damaged files, names, every shipped file), `settings_facts_tests.cpp`, `zone_list_tests.cpp`, `settings_view_tests.cpp`, `admin_tests.cpp`; matrix 405 changes the zone through the dialog and reads the bar. Guest: `libctest` (`CheckZones`), matrix cases 380 and 381 (`TIMEZONE_TEST`: `timezone`, `date`, `ls -l` against the host's zone data). Desktop: `tests/unit/scene/zone_tests.cpp` (bar, calendar, auto appearance) matrix cases 400 and 401 (`SESSION_PART=zone`: login and lock screens) and the end of cases 380 and 381 (bar and calendar, read by `uitest`).
