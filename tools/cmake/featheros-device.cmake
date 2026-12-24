# Default toolchain file of the on-device cmake (cmake.cxx loads it when none is given): the
# compilers are the toolrun launchers in /opt/dev, which raise the page limit clang needs.
set(CMAKE_SYSTEM_NAME FeatherOS)
set(CMAKE_C_COMPILER /opt/dev/cc)
set(CMAKE_CXX_COMPILER /opt/dev/c++)
set(CMAKE_AR /opt/dev/ar CACHE FILEPATH "")
set(CMAKE_RANLIB /opt/dev/ranlib CACHE FILEPATH "")
set(CMAKE_C_COMPILER_WORKS 1)
set(CMAKE_CXX_COMPILER_WORKS 1)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_SKIP_RPATH ON)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
