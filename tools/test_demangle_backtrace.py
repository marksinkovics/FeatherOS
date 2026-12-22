#!/usr/bin/env python3
"""Self test of demangle_backtrace.py."""

import unittest

import demangle_backtrace as d

LOG = [
    "boot ok\n",
    "KERN/BACKTRACE #0 0xffffffff80001234 _ZN9FeatherOS5Panic5PanicE+0x10\n",
    "KERN/BACKTRACE #1 0xffffffff80001300 kmain+0x4\n",
    "KERN/BACKTRACE end\n",
]


class FallbackTest(unittest.TestCase):
    def test_plain(self):
        self.assertEqual(d.fallback("_Z5kmainv"), "kmain(...)")

    def test_nested(self):
        self.assertEqual(
            d.fallback("_ZN9FeatherOS5PanicEv"), "FeatherOS::Panic(...)"
        )

    def test_destructor(self):
        self.assertEqual(d.fallback("_ZN3FooD2Ev"), "Foo::~Foo(...)")

    def test_c_name_and_garbage(self):
        self.assertEqual(d.fallback("kmain"), "kmain")
        self.assertEqual(d.fallback("_ZN99x"), "_ZN99x")


class LinesTest(unittest.TestCase):
    def test_only_backtrace_lines_change(self):
        out = d.demangle_lines(LOG, lambda names: [n.upper() for n in names])
        self.assertEqual(out[0], LOG[0])
        self.assertEqual(out[3], LOG[3])
        self.assertTrue(out[1].endswith(" _ZN9FEATHEROS5PANIC5PANICE+0x10\n"))
        self.assertTrue(out[2].endswith(" KMAIN+0x4\n"))

    def test_default_demangler_keeps_offsets(self):
        out = d.demangle_lines(LOG)
        self.assertIn("+0x10", out[1])
        self.assertIn("FeatherOS", out[1])
        self.assertNotIn("_ZN", out[1])


if __name__ == "__main__":
    unittest.main()
