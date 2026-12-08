#ifndef FEATHEROS_USER_WINTEST_LAYER_H
#define FEATHEROS_USER_WINTEST_LAYER_H

namespace FeatherOS::Wintest
{

// `wintest --layer SPEC ...` (M42 1.3): a stand-in for the shell that opens layer surfaces, so the
// compositor's placement, zones and input rectangles can be checked before the shell program
// exists. It needs the Shell role, which `compositor --start-role shell` gives it.
bool IsLayerMode(const char* flag);

int RunLayer(int argc, char** argv);

extern const char LayerHelp[];

} // namespace FeatherOS::Wintest

#endif
