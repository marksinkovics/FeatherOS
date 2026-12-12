#include "kernel/accounts.h"

#include "kernel/sync/spinlock.h"

namespace FeatherOS::Accounts
{

namespace
{

constexpr uint64_t Unlimited = UINT64_MAX;
constexpr uint64_t ProcessesPerUser = 128;

struct Account
{
    uint32_t user;
    uint64_t count[ResourceCount];
    // The part of count that confined processes hold.
    uint64_t confined[ResourceCount];
};

constexpr Limits NoLimits()
{
    Limits limits{};
    for (uint64_t& each : limits.each)
    {
        each = Unlimited;
    }
    return limits;
}

constinit Sync::SpinLock accounts_lock;
constinit Limits user_limits GUARDED_BY(accounts_lock) = NoLimits();
constinit Limits total_limits GUARDED_BY(accounts_lock) = NoLimits();
constinit Account root GUARDED_BY(accounts_lock){};
constinit Account accounts[MaximumUserAccounts] GUARDED_BY(accounts_lock){};
// What all users other than 0 hold, whichever account it is in.
constinit uint64_t totals[ResourceCount] GUARDED_BY(accounts_lock){};

size_t Index(Resource resource)
{
    return static_cast<size_t>(resource);
}

bool Empty(const Account& account)
{
    for (const uint64_t count : account.count)
    {
        if (count != 0)
        {
            return false;
        }
    }
    return true;
}

bool Fits(uint64_t held, uint64_t amount, uint64_t cap)
{
    return held <= cap && amount <= cap - held;
}

uint64_t ThreeQuarters(uint64_t value)
{
    return value / 4 * 3 + value % 4 * 3 / 4;
}

// A user's limit, a sixteenth more for a helped process.
uint64_t Cap(uint64_t limit, bool helped)
{
    if (!helped || limit == Unlimited)
    {
        return limit;
    }
    return limit + limit / 16;
}

Account* Find(uint32_t user) REQUIRES(accounts_lock)
{
    for (Account& account : accounts)
    {
        if (account.user == user && !Empty(account))
        {
            return &account;
        }
    }
    return nullptr;
}

// A user with nothing charged keeps no account: an empty one is free for any user.
Account* FindOrFree(uint32_t user) REQUIRES(accounts_lock)
{
    Account* found = Find(user);
    if (found != nullptr)
    {
        return found;
    }
    for (Account& account : accounts)
    {
        if (Empty(account))
        {
            account.user = user;
            return &account;
        }
    }
    return nullptr;
}

uint64_t Take(uint64_t& held, uint64_t amount)
{
    const uint64_t taken = amount < held ? amount : held;
    held -= taken;
    return taken;
}

size_t Decimal(uint64_t value, char* out)
{
    char digits[20];
    size_t count = 0;
    do
    {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    for (size_t i = 0; i < count; i++)
    {
        out[i] = digits[count - 1 - i];
    }
    return count;
}

// 4 numbers of up to 20 digits, 3 spaces and the newline.
constexpr size_t MaximumLine = 4 * 20 + 3 + 1;

size_t FormatLine(char* out, uint32_t user, const uint64_t* count)
{
    const uint64_t fields[4] = {user, count[Index(Resource::Processes)],
                                count[Index(Resource::UserPages)],
                                count[Index(Resource::KernelBytes)]};
    size_t length = 0;
    for (size_t i = 0; i < 4; i++)
    {
        length += Decimal(fields[i], out + length);
        out[length++] = i == 3 ? '\n' : ' ';
    }
    return length;
}

} // namespace

void Configure(uint64_t total_frames, uint64_t ram_bytes, const uint64_t* pool_sizes)
{
    Limits user = NoLimits();
    Limits total = NoLimits();
    user.each[Index(Resource::Processes)] = ProcessesPerUser;
    user.each[Index(Resource::UserPages)] = total_frames / 2;
    total.each[Index(Resource::UserPages)] = ThreeQuarters(total_frames);
    user.each[Index(Resource::KernelBytes)] = ram_bytes / 8;
    for (size_t i = Index(Resource::LocalConnections); i < ResourceCount; i++)
    {
        user.each[i] = pool_sizes[i] / 4;
        total.each[i] = ThreeQuarters(pool_sizes[i]);
    }

    Sync::SpinLockGuard guard(accounts_lock);
    user_limits = user;
    total_limits = total;
}

bool Charge(const Payer& payer, Resource resource, uint64_t amount)
{
    const size_t r = Index(resource);
    Sync::SpinLockGuard guard(accounts_lock);
    if (payer.user == 0)
    {
        root.count[r] += amount;
        return true;
    }
    if (amount == 0)
    {
        return true;
    }
    Account* account = FindOrFree(payer.user);
    if (account == nullptr)
    {
        return false;
    }
    const uint64_t cap = Cap(user_limits.each[r], payer.helped);
    if (!Fits(account->count[r], amount, cap) || !Fits(totals[r], amount, total_limits.each[r]) ||
        (payer.confined && !Fits(account->confined[r], amount, cap / 2)))
    {
        return false;
    }
    account->count[r] += amount;
    totals[r] += amount;
    if (payer.confined)
    {
        account->confined[r] += amount;
    }
    return true;
}

void Uncharge(const Payer& payer, Resource resource, uint64_t amount)
{
    const size_t r = Index(resource);
    Sync::SpinLockGuard guard(accounts_lock);
    if (payer.user == 0)
    {
        Take(root.count[r], amount);
        return;
    }
    Account* account = Find(payer.user);
    if (account == nullptr)
    {
        return;
    }
    Take(totals[r], Take(account->count[r], amount));
    if (payer.confined)
    {
        Take(account->confined[r], amount);
    }
}

bool Open(uint32_t user)
{
    if (user == 0)
    {
        return true;
    }
    Sync::SpinLockGuard guard(accounts_lock);
    if (Find(user) != nullptr)
    {
        return true;
    }
    for (const Account& account : accounts)
    {
        if (Empty(account))
        {
            return true;
        }
    }
    return false;
}

uint64_t Format(char* buffer, uint64_t capacity)
{
    struct Line
    {
        uint32_t user;
        uint64_t count[ResourceCount];
    };
    Line lines[MaximumUserAccounts + 1];
    size_t line_count = 0;
    {
        Sync::SpinLockGuard guard(accounts_lock);
        lines[line_count].user = 0;
        for (size_t i = 0; i < ResourceCount; i++)
        {
            lines[line_count].count[i] = root.count[i];
        }
        line_count++;
        for (const Account& account : accounts)
        {
            if (Empty(account))
            {
                continue;
            }
            lines[line_count].user = account.user;
            for (size_t i = 0; i < ResourceCount; i++)
            {
                lines[line_count].count[i] = account.count[i];
            }
            line_count++;
        }
    }

    uint64_t written = 0;
    for (size_t i = 0; i < line_count; i++)
    {
        char text[MaximumLine];
        const size_t length = FormatLine(text, lines[i].user, lines[i].count);
        if (written + length > capacity)
        {
            break;
        }
        for (size_t k = 0; k < length; k++)
        {
            buffer[written + k] = text[k];
        }
        written += length;
    }
    return written;
}

Limits UserLimits()
{
    Sync::SpinLockGuard guard(accounts_lock);
    return user_limits;
}

Limits TotalLimits()
{
    Sync::SpinLockGuard guard(accounts_lock);
    return total_limits;
}

uint64_t Charged(uint32_t user, Resource resource)
{
    Sync::SpinLockGuard guard(accounts_lock);
    if (user == 0)
    {
        return root.count[Index(resource)];
    }
    const Account* account = Find(user);
    return account != nullptr ? account->count[Index(resource)] : 0;
}

void Reset()
{
    Sync::SpinLockGuard guard(accounts_lock);
    root = Account{};
    for (Account& account : accounts)
    {
        account = Account{};
    }
    for (uint64_t& total : totals)
    {
        total = 0;
    }
    user_limits = NoLimits();
    total_limits = NoLimits();
}

} // namespace FeatherOS::Accounts
