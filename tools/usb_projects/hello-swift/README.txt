hello-swift: a Swift program (full Swift: print, arrays, closures).

Build in the code editor: open /opt/work/hello-swift/main.swift, press Build
(runs ninja on build.ninja, which calls swiftc; Run starts build/hello). The
compile takes about a minute. Delete build.ninja to use the Makefile instead.

Build in the terminal:
  cd /opt/work/hello-swift
  make              (or: swiftc main.swift -o build/hello)
  ./build/hello

It prints:
  hello from FeatherOS Swift
  sum of squares 1..10 = 385
