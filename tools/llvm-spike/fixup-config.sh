#!/bin/bash
# usage: fixup-config.sh <build-dir>  : hand edits of the generated LLVM config headers for FeatherOS
B=$1
sed -i '' -e 's/#define HAVE_SBRK 1/#define HAVE_SBRK 0/' -e 's/#define HAVE_REGISTER_FRAME 1/#define HAVE_REGISTER_FRAME 0/' -e 's/#define HAVE_DEREGISTER_FRAME 1/#define HAVE_DEREGISTER_FRAME 0/' -e 's/#define HAVE_UNW_ADD_DYNAMIC_FDE 1/#define HAVE_UNW_ADD_DYNAMIC_FDE 0/' -e 's/#define HAVE__UNWIND_BACKTRACE 1/#define HAVE__UNWIND_BACKTRACE 0/' $B/include/llvm/Config/config.h
sed -i '' -e 's|^/\* #undef LLVM_ON_UNIX \*/|#define LLVM_ON_UNIX 1|' -e 's|^#undef LLVM_ON_UNIX|#define LLVM_ON_UNIX 1|' $B/include/llvm/Config/llvm-config.h
