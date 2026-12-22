from smoke.cases.base import KernelTest


class Panic(KernelTest):
    expected = "KERN/PANIC: Intentional panic test"
    failure = "expected panic record was not observed"
    passed = "expected panic was reported over serial"
    # The backtrace follows the panic line, so the run ends at its last line.
    backtrace_end = "KERN/BACKTRACE end"

    def Markers(self):
        return (self.backtrace_end.encode(),)

    def Check(self, result):
        failure = super().Check(result)
        if failure:
            return failure
        if "KERN/BACKTRACE #" not in result.output:
            return "the panic printed no backtrace"
        for name in ("BacktraceTestInner", "BacktraceTestOuter"):
            if name not in result.output:
                return f"the panic backtrace does not name {name}"
        return None
