#ifndef FEATHEROS_X86_64_KEYBOARD_H
#define FEATHEROS_X86_64_KEYBOARD_H

namespace FeatherOS::Arch::X86_64
{

bool InitializeKeyboard();
void PollKeyboard();
// With the other CPUs stopped and interrupts off, before a restart or power-off.
void QuiesceKeyboard();

} // namespace FeatherOS::Arch::X86_64

#endif