#ifndef FEATHEROS_VIRTUAL_MEMORY_H
#define FEATHEROS_VIRTUAL_MEMORY_H

#include <stdint.h>

namespace FeatherOS::Memory
{

enum class PageFlags : uint8_t
{
    Read = 1,
    Write = 2,
    Execute = 4,
    User = 8,
    // Uncached, strongly ordered device registers; kernel mappings only.
    Device = 16,
    // x86-64 with the PAT programmed only; kernel mappings only.
    WriteCombining = 32,
};

struct AddressSpace
{
    uint64_t root_physical_address;
};

constexpr PageFlags operator|(PageFlags left, PageFlags right)
{
    return static_cast<PageFlags>(static_cast<uint8_t>(left) | static_cast<uint8_t>(right));
}

bool InitializeVirtualMemory(uint64_t hhdm_offset);
bool MapPage(uint64_t virtual_address, uint64_t physical_address, PageFlags flags);
bool UnmapPage(uint64_t virtual_address);
bool CreateAddressSpace(AddressSpace* address_space);
bool DestroyAddressSpace(AddressSpace* address_space);
bool MapPage(AddressSpace& address_space, uint64_t virtual_address, uint64_t physical_address,
             PageFlags flags);
bool ProtectPage(AddressSpace& address_space, uint64_t virtual_address, PageFlags flags);
// Resolves a present, user-accessible 4 KiB page; fails for unmapped and kernel-only addresses.
bool TranslateUserPage(const AddressSpace& address_space, uint64_t virtual_address,
                       uint64_t* physical_address, bool* writable);
// Removes a present user page and returns its frame, which the caller frees only after
// ShootDownUserMappings: until then, another CPU running the address space may still reach it.
// The kernel reads and writes user pages only through Memory::UserCopy, which resolves and uses
// each page under the process's memory lock; so once the unmapper has cleared the entry under that
// lock, dropped it and shot down, no kernel pointer to the frame is left and it may be freed.
bool UnmapUserPage(AddressSpace& address_space, uint64_t virtual_address,
                   uint64_t* physical_address);
// Returns once no CPU can still use a translation for a page unmapped from address_space. Call
// it with no spinlock held, since it waits for the other CPUs.
void ShootDownUserMappings(const AddressSpace& address_space);
bool ActivateAddressSpace(const AddressSpace& address_space);
void ActivateKernelAddressSpace();

} // namespace FeatherOS::Memory

#endif