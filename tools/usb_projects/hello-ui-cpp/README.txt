hello-ui-cpp: a desktop window on the C++ toolkit (user/ui): a label and a
button that changes the label ("Clicked N times"). The toolkit headers are in
/opt/include/user, the library is /opt/lib/libfeatheros_user.a.

Build in the code editor: open /opt/work/hello-ui-cpp/main.cpp, press Build
(ninja on build.ninja; delete it to use the Makefile), then Run. The window
opens on the desktop; the compile takes a few minutes.

Build in the terminal:
  cd /opt/work/hello-ui-cpp
  make              (or: ninja)
  ./hello           (needs the desktop session; from a text console it says
                     "cannot connect to the compositor")
