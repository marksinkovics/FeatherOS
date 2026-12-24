#ifndef FEATHEROS_ENTROPY_VIRTIO_RNG_H
#define FEATHEROS_ENTROPY_VIRTIO_RNG_H

namespace FeatherOS::Entropy
{

// Finds a virtio-rng PCI device, mixes 32 of its bytes into the kernel's pool and keeps it for
// later reseeds. False when the machine has none. Polled, no interrupts.
bool InitializeVirtioRng(const void* platform_data);

} // namespace FeatherOS::Entropy

#endif
