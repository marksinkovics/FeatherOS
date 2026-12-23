// Symbols the swift-frontend link cannot resolve yet; each entry carries a tag and is listed in
// docs/plans/l4-swift-0c.md. Linked as an archive: a definition in our libc wins once it exists.
#include "swift/Basic/LLVM.h"
#include "swift/Bridging/BasicSwift.h"
#include "swift/Immediate/Immediate.h"
#include "swift/SIL/SILModule.h"

#include <stdio.h>
#include <stdlib.h>

namespace swift {
int mainEntry(int argc, const char** argv);
}

// [shim] -ffreestanding mangles main() in tools/driver/driver.cpp, so crt0 cannot find it.
extern "C" int main(int argc, char** argv)
{
    return swift::mainEntry(argc, const_cast<const char**>(argv));
}

#ifndef SWIFT_BUILD_SWIFT_SYNTAX
// [no-swift-syntax] Called only from ASTGen's Swift code, which this build leaves out.
extern "C" void* swift_Basic_createStaticBuildConfiguration(BridgedLangOptions)
{
    fputs("swift-frontend: swift-syntax is not built in\n", stderr);
    abort();
}

extern "C" void swift_Basic_freeStaticBuildConfiguration(void*)
{
}
#else
// [no-ide-utils] The refactoring name matcher lives in SwiftIDEUtils, which the frontend never calls.
extern "C" void* swift_SwiftIDEUtilsBridging_runNameMatcher(const void*, const void*, size_t)
{
    fputs("swift-frontend: the name matcher is not built in\n", stderr);
    abort();
}
#endif

// [no-jit] libImmediate needs LLVM's ORC JIT, which this build omits: -interpret and the REPL fail.
namespace swift {
int RunImmediately(CompilerInstance&, const ProcessCmdLine&, const IRGenOptions&,
                   const SILOptions&, std::unique_ptr<SILModule>&&)
{
    fputs("swift-frontend: the interpreter is not available\n", stderr);
    return -1;
}

int RunImmediatelyFromAST(CompilerInstance&)
{
    fputs("swift-frontend: the interpreter is not available\n", stderr);
    return -1;
}
}
