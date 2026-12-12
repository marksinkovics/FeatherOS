#include "kernel/security/credentials.h"

#include "kernel/memory/heap.h"

#include <new>
#include <utility>

namespace FeatherOS::Security
{

namespace
{

std::atomic<uint64_t> live_objects{0};

} // namespace

constinit Credentials Kernel{
    {.user = 0,
     .group = 0,
     .real_user = 0,
     .real_group = 0,
     .saved_user = 0,
     .saved_group = 0,
     .group_count = 0,
     .groups = {},
     .flags = 0,
     .permitted = User::RightsAll,
     .base = User::RightsAll,
     .view = nullptr},
    1,
    User::RightsAll,
};

Credentials* Create(const Fields& fields)
{
    void* memory = Memory::Allocate(sizeof(Credentials));
    if (memory == nullptr)
    {
        return nullptr;
    }
    auto* credentials = new (memory) Credentials{fields, 1, 0};
    Acquire(credentials->view);
    credentials->rights = Effective(fields.permitted, fields.base, fields.user);
    live_objects.fetch_add(1, std::memory_order_relaxed);
    return credentials;
}

const Credentials* Acquire(const Credentials* credentials)
{
    if (credentials != nullptr && credentials != &Kernel)
    {
        credentials->references.fetch_add(1, std::memory_order_relaxed);
    }
    return credentials;
}

void Release(const Credentials* credentials)
{
    if (credentials == nullptr || credentials == &Kernel)
    {
        return;
    }
    if (credentials->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    {
        auto* object = const_cast<Credentials*>(credentials);
        const View* view = object->view;
        object->~Credentials();
        Memory::Deallocate(object);
        live_objects.fetch_sub(1, std::memory_order_relaxed);
        Release(view);
    }
}

Snapshot::Snapshot(const Credentials* adopted) : credentials(adopted) {}

Snapshot::~Snapshot()
{
    Release(credentials);
}

Snapshot::Snapshot(Snapshot&& other) : credentials(other.Detach()) {}

Snapshot& Snapshot::operator=(Snapshot&& other)
{
    if (this != &other)
    {
        Release(credentials);
        credentials = other.Detach();
    }
    return *this;
}

const Credentials* Snapshot::Get() const
{
    return credentials;
}

const Credentials& Snapshot::operator*() const
{
    return *credentials;
}

const Credentials* Snapshot::operator->() const
{
    return credentials;
}

Snapshot::operator bool() const
{
    return credentials != nullptr;
}

const Credentials* Snapshot::Detach()
{
    return std::exchange(credentials, nullptr);
}

Slot::Slot(const Credentials* adopted) : current(adopted) {}

Snapshot Slot::Take() const
{
    return Snapshot(Acquire(current));
}

const Credentials* Slot::Peek() const
{
    return current;
}

bool Slot::Holds(const Snapshot& snapshot) const
{
    return snapshot.Get() != nullptr && current == snapshot.Get();
}

bool Slot::ReplaceIf(const Snapshot& expected, const Credentials* adopted)
{
    if (expected.Get() == nullptr || current != expected.Get())
    {
        return false;
    }
    // Not the last reference: `expected` holds one of its own.
    Release(current);
    current = adopted;
    return true;
}

const Credentials* Slot::Detach()
{
    return std::exchange(current, nullptr);
}

Fields FieldsOf(const Credentials& credentials)
{
    return credentials;
}

User::ProcessCredentials ToProcessCredentials(const Credentials& credentials, uint32_t file_mask)
{
    User::ProcessCredentials result{};
    result.user = credentials.user;
    result.group = credentials.group;
    result.real_user = credentials.real_user;
    result.real_group = credentials.real_group;
    result.saved_user = credentials.saved_user;
    result.saved_group = credentials.saved_group;
    result.group_count = credentials.group_count;
    result.file_mask = file_mask;
    for (uint32_t index = 0; index < User::MaximumGroups; ++index)
    {
        result.groups[index] = index < credentials.group_count ? credentials.groups[index] : 0;
    }
    result.rights = credentials.rights;
    result.flags = credentials.flags & User::CredentialSetId;
    if (credentials.view != nullptr)
    {
        result.flags |= User::CredentialConfined;
        result.view_count = credentials.view->count;
    }
    return result;
}

User::PeerCredentials ToPeerCredentials(const Credentials& credentials, uint64_t process)
{
    User::PeerCredentials result{};
    result.process = process;
    result.rights = credentials.rights;
    result.user = credentials.user;
    result.group = credentials.group;
    result.real_user = credentials.real_user;
    result.flags = credentials.flags & User::CredentialSetId;
    if (credentials.view != nullptr)
    {
        result.flags |= User::CredentialConfined;
    }
    return result;
}

User::PeerCredentials PairPeerCredentials(uint64_t process)
{
    User::PeerCredentials result{};
    result.process = process;
    result.user = User::PeerUnknownId;
    result.group = User::PeerUnknownId;
    result.real_user = User::PeerUnknownId;
    result.flags = User::CredentialPair;
    return result;
}

bool Has(const Credentials& credentials, uint64_t rights)
{
    return (credentials.rights & rights) == rights;
}

bool RealRoot(const Credentials& credentials)
{
    return credentials.real_user == 0;
}

bool InGroup(const Credentials& credentials, uint32_t group)
{
    if (credentials.group == group)
    {
        return true;
    }
    for (uint32_t index = 0; index < credentials.group_count && index < User::MaximumGroups;
         ++index)
    {
        if (credentials.groups[index] == group)
        {
            return true;
        }
    }
    return false;
}

uint64_t LiveCount()
{
    return live_objects.load(std::memory_order_relaxed);
}

} // namespace FeatherOS::Security
