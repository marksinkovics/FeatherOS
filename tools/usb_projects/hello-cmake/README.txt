hello-cmake: a CMake project with a static library (shapes) and an executable
(hello_cmake) that links it. C++20, no install step.

Build in the code editor: open /opt/work/hello-cmake/app/main.cpp (or the
folder with File > Open Folder), press Build (cmake configures into build/,
then ninja builds), then Run: the editor starts the first executable target of
build/build.ninja, build/hello_cmake. Clean removes build/.

Build in the terminal:
  cd /opt/work/hello-cmake
  cmake -G Ninja -S . -B build
  ninja -C build
  ./build/hello_cmake

It prints:
  hello from FeatherOS CMake
  square area 9
  strip area 10
  door area 8
  total area 27
  largest strip
