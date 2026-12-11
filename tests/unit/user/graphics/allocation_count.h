#ifndef FEATHEROS_TESTS_USER_GRAPHICS_ALLOCATION_COUNT_H
#define FEATHEROS_TESTS_USER_GRAPHICS_ALLOCATION_COUNT_H

#include <cstddef>

namespace FeatherOS::TestSupport
{

// The bytes passed to operator new between the two calls (outline_renderer_tests.cpp replaces it).
void StartCountingAllocations();
size_t StopCountingAllocations();

} // namespace FeatherOS::TestSupport

#endif
