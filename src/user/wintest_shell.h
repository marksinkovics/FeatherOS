#ifndef FEATHEROS_USER_WINTEST_SHELL_H
#define FEATHEROS_USER_WINTEST_SHELL_H

namespace FeatherOS::Wintest
{

// `wintest --app ID` and `wintest --shell-hostile` (M42 1.5): an app that tells the compositor
// what it is, and a stand-in for the shell that attaches and then asks for what it must not get.
bool IsShellMode(const char* flag);

int RunShellMode(int argc, char** argv);

extern const char ShellHelp[];

} // namespace FeatherOS::Wintest

#endif
