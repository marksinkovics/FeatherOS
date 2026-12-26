hello-cpp: a C++ program with std::vector, std::string and iostream.

Build in the code editor: open /opt/work/hello-cpp/main.cpp, press Build
(runs ninja on build.ninja; Run starts build/hello). Delete build.ninja to make
the Build button use the Makefile instead.

Build in the terminal:
  cd /opt/work/hello-cpp
  make              (or: ninja)
  ./build/hello
With CMake:
  cmake -G Ninja -S . -B build && ninja -C build && ./build/hello

It prints:
  hello from FeatherOS C++
  sum of squares 1..10 = 385
