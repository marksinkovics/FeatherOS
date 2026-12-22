// Hand-written replacement for the generated llvm/Config/config.h: what LLVM's Support library
// needs on FeatherOS (our libc, no zlib, zstd, libxml2, terminfo or backtraces).
#ifndef CONFIG_H
#define CONFIG_H

#define BUG_REPORT_URL "https://github.com/llvm/llvm-project/issues/"
#define ENABLE_BACKTRACES 0
#define ENABLE_CRASH_OVERRIDES 0
#define LLVM_ENABLE_CRASH_DUMPS 0
#define LLVM_WINDOWS_PREFER_FORWARD_SLASH 0
#define HAVE_CRASHREPORTER_INFO 0
#define HAVE_DECL_ARC4RANDOM 0
#define HAVE_DECL_FE_ALL_EXCEPT 0
#define HAVE_DECL_FE_INEXACT 0
#define HAVE_DECL_STRERROR_S 0
#define HAVE_DLOPEN 0
#define HAVE_GETRUSAGE 1
#define HAVE_ISATTY 1
#define HAVE_LIBPTHREAD 1
#define HAVE_POSIX_SPAWN 0
#define HAVE_PTHREAD_H 1
#define HAVE_PTHREAD_MUTEX_LOCK 1
#define HAVE_PTHREAD_RWLOCK_INIT 1
#define HAVE_SETENV 1
#define HAVE_STRERROR_R 1
#define HAVE_SYSCONF 1
#define HAVE_SYS_MMAN_H 1
#define HAVE_SYS_IOCTL_H 1
#define HAVE_STRUCT_STAT_ST_MTIM_TV_NSEC 1
#define HAVE_UNISTD_H 1
#define HAVE_ICU 0
#define HAVE_ICONV 0
#define LLVM_VERSION_PRINTER_SHOW_HOST_TARGET_INFO 1
#define LLVM_VERSION_PRINTER_SHOW_BUILD_CONFIG 1
#define LTDL_SHLIB_EXT ".so"
#define LLVM_PLUGIN_EXT ".so"
#define PACKAGE_BUGREPORT "https://github.com/llvm/llvm-project/issues/"
#define PACKAGE_NAME "LLVM"
#define PACKAGE_STRING "LLVM 21.1.6"
#define PACKAGE_VERSION "21.1.6"
#define LLVM_GISEL_COV_ENABLED 0
#define LLVM_SUPPORT_XCODE_SIGNPOSTS 0
#define HAVE_BUILTIN_THREAD_POINTER 1

#endif
