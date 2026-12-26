hello-ui-swift: a desktop window from Swift: a label and a button that changes
the label ("Clicked N times"). It calls the C++ toolkit classes directly
(Swift C++ interoperability, Toolkit.apinotes); toolkit.h is the small factory
header that Swift needs (it cannot construct them or pass a std::function).

swiftc does not do C++ interoperability yet, so the project calls the two
tools itself: compile.rsp is the swift-frontend command line, link.rsp the
ld.lld one. They name the x86-64 target.

Build in the code editor: open /opt/work/hello-ui-swift/main.swift, press Build
(ninja on build.ninja), then Run. The compile takes several minutes and up to
about 400 MB of memory; the window opens on the desktop.

Build in the terminal:
  cd /opt/work/hello-ui-swift
  make              (or: ninja)
  ./hello           (needs the desktop session; from a text console it says
                     "hello-ui-swift: no compositor")
