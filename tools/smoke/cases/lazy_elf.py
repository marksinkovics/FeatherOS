from smoke.cases.perf import Perf, Snapshots

# Measured on x86-64 with lazy loading: 5,752 pages and 7.2 MB read for the
# cold `clang++ --version`, against 24,504 pages and 103.8 MB loaded eagerly;
# the bounds are about twice the measured values.
COLD_LAZY_PAGES = 12000
COLD_READ_BYTES = 16 * 1024 * 1024


class LazyElf(Perf):
    passed = (
        "clang++ started from page faults on its read-only segments, read "
        "a fraction of its file, and compiled a C++ file"
    )

    def Check(self, result):
        failed = super().Check(result)
        if failed is not None:
            return failed
        marks = Snapshots(result.output)
        if 0 not in marks or 1 not in marks:
            return (
                "no /proc/perf snapshots around the cold start"
                + result.limit_note
            )
        before, after = marks[0], marks[1]
        filled = (
            after.get("event lazy_fill", [0, 0, 0])[2]
            - before.get("event lazy_fill", [0, 0, 0])[2]
        )
        if filled <= 0:
            return (
                f"the cold start filled no page on demand{result.limit_note}"
            )
        if filled > COLD_LAZY_PAGES:
            return (
                f"the cold start filled {filled} pages (bound "
                f"{COLD_LAZY_PAGES}){result.limit_note}"
            )
        read = after["event program_read"][2] - before["event program_read"][2]
        if read > COLD_READ_BYTES:
            return (
                f"the cold start read {read} program bytes (bound "
                f"{COLD_READ_BYTES}){result.limit_note}"
            )
        return None
