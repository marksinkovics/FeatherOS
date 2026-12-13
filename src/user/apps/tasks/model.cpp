#include "user/apps/tasks/model.h"

#include "user/desktop/session/control.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace FeatherOS::TasksApp
{

namespace
{

uint64_t Elapsed(uint64_t later, uint64_t earlier)
{
    return later > earlier ? later - earlier : 0;
}

uint64_t PerSecond(uint64_t bytes, uint64_t milliseconds)
{
    return milliseconds == 0 ? 0 : bytes * 1000 / milliseconds;
}

Rates ComputeRates(const Sample& previous, const Sample& current)
{
    Rates rates = {};
    const uint64_t milliseconds = Elapsed(current.time_milliseconds, previous.time_milliseconds);
    uint64_t read = 0;
    uint64_t written = 0;
    for (const DiskUsage& disk : current.disks)
    {
        for (const DiskUsage& before : previous.disks)
        {
            if (before.name == disk.name)
            {
                read += Elapsed(disk.read_sectors, before.read_sectors) * disk.sector_bytes;
                written +=
                    Elapsed(disk.written_sectors, before.written_sectors) * disk.sector_bytes;
                break;
            }
        }
    }
    uint64_t received = 0;
    uint64_t sent = 0;
    for (const InterfaceUsage& interface : current.interfaces)
    {
        for (const InterfaceUsage& before : previous.interfaces)
        {
            if (before.name == interface.name)
            {
                received += Elapsed(interface.rx_bytes, before.rx_bytes);
                sent += Elapsed(interface.tx_bytes, before.tx_bytes);
                break;
            }
        }
    }
    rates.disk_read = PerSecond(read, milliseconds);
    rates.disk_write = PerSecond(written, milliseconds);
    rates.network_receive = PerSecond(received, milliseconds);
    rates.network_send = PerSecond(sent, milliseconds);
    return rates;
}

} // namespace

void Ring::Push(uint64_t value)
{
    if (size_ < GraphPoints)
    {
        values_[(first_ + size_) % GraphPoints] = value;
        ++size_;
        return;
    }
    values_[first_] = value;
    first_ = (first_ + 1) % GraphPoints;
}

void Ring::Clear()
{
    first_ = 0;
    size_ = 0;
}

size_t Ring::Size() const
{
    return size_;
}

uint64_t Ring::At(size_t index) const
{
    return index < size_ ? values_[(first_ + index) % GraphPoints] : 0;
}

const char* StateWord(char state)
{
    switch (state)
    {
    case 'R':
        return "running";
    case 'S':
        return "sleeping";
    case 'T':
        return "stopped";
    default:
        return "zombie";
    }
}

namespace
{

// Any program can be named "portal", so the parent decides: the portal is the child of the
// desktop supervisor, and an unprivileged user cannot start a child of the root `desktop`.
void MarkFilePortal(std::vector<Row>* rows)
{
    std::unordered_set<uint64_t> desktops;
    for (const Row& row : *rows)
    {
        if (row.user_id == 0 && row.name == "desktop")
        {
            desktops.insert(row.pid);
        }
    }
    for (Row& row : *rows)
    {
        row.file_portal =
            row.name == Desktop::Session::PortalAppId && desktops.count(row.parent) != 0;
    }
}

} // namespace

Step ComputeStep(const Sample* previous, const Sample& current, const UserNames& names)
{
    Step step;
    const size_t cpus = static_cast<size_t>(current.system.cpus);
    step.cpu_permille.assign(cpus, 0);
    step.memory_total_kilobytes = current.memory.total_kilobytes;
    step.memory_used_kilobytes =
        Elapsed(current.memory.total_kilobytes, current.memory.free_kilobytes);

    std::unordered_map<uint64_t, const User::ProcessInfo*> earlier;
    if (previous != nullptr)
    {
        earlier.reserve(previous->processes.size());
        for (const User::ProcessInfo& process : previous->processes)
        {
            earlier.emplace(process.pid, &process);
        }
        const uint64_t wall =
            Elapsed(current.system.uptime_milliseconds, previous->system.uptime_milliseconds);
        for (size_t cpu = 0; cpu < cpus && cpu < previous->system.cpus; ++cpu)
        {
            step.cpu_permille[cpu] =
                User::CpuPermille(Elapsed(current.system.busy_milliseconds[cpu],
                                          previous->system.busy_milliseconds[cpu]),
                                  wall);
        }
        step.total_permille = User::SystemPermille(previous->system, current.system);
        step.rates = ComputeRates(*previous, current);
    }

    std::unordered_map<uint64_t, std::string> user_names;
    step.rows.reserve(current.processes.size());
    for (const User::ProcessInfo& process : current.processes)
    {
        Row row;
        row.pid = process.pid;
        row.parent = process.parent;
        row.user_id = process.user;
        row.name = process.name;
        auto name = user_names.find(process.user);
        if (name == user_names.end())
        {
            name = user_names.emplace(process.user, names(process.user)).first;
        }
        row.user = name->second;
        row.state = process.state;
        row.memory_kilobytes = process.pages * PageKilobytes;
        row.threads = process.threads;
        row.start_milliseconds = process.start_milliseconds;
        row.cpu_permille = 0;
        if (previous != nullptr)
        {
            const auto found = earlier.find(process.pid);
            row.cpu_permille =
                User::ProcessPermille(found != earlier.end() ? found->second : nullptr, process,
                                      previous->system, current.system);
        }
        step.rows.push_back(std::move(row));
    }
    MarkFilePortal(&step.rows);
    return step;
}

bool RowLess(const Row& left, const Row& right, Column column)
{
    switch (column)
    {
    case Column::Name:
        return left.name < right.name;
    case Column::Pid:
        return left.pid < right.pid;
    case Column::User:
        return left.user < right.user;
    case Column::Cpu:
        return left.cpu_permille < right.cpu_permille;
    case Column::Memory:
        return left.memory_kilobytes < right.memory_kilobytes;
    case Column::State:
        return left.state < right.state;
    }
    return false;
}

Model::Model(UserNames names) : names_(std::move(names)) {}

void Model::Feed(const Sample& sample)
{
    Step step = ComputeStep(previous_ ? &*previous_ : nullptr, sample, names_);
    rows_ = std::move(step.rows);
    cpu_permille_ = std::move(step.cpu_permille);
    total_permille_ = step.total_permille;
    memory_used_ = step.memory_used_kilobytes;
    memory_total_ = step.memory_total_kilobytes;
    rates_ = step.rates;

    if (cpu_rings_.size() != cpu_permille_.size())
    {
        cpu_rings_.assign(cpu_permille_.size(), Ring());
    }
    for (size_t cpu = 0; cpu < cpu_permille_.size(); ++cpu)
    {
        cpu_rings_[cpu].Push(cpu_permille_[cpu]);
    }
    total_ring_.Push(total_permille_);
    memory_ring_.Push(memory_used_);
    disk_read_ring_.Push(rates_.disk_read);
    disk_write_ring_.Push(rates_.disk_write);
    network_receive_ring_.Push(rates_.network_receive);
    network_send_ring_.Push(rates_.network_send);

    previous_ = sample;
    Sort();
    if (selected_ && !SelectedIndex())
    {
        selected_.reset();
    }
}

void Model::SortBy(Column column, bool descending)
{
    column_ = column;
    descending_ = descending;
    Sort();
}

void Model::Sort()
{
    std::sort(rows_.begin(), rows_.end(),
              [this](const Row& left, const Row& right)
              {
                  if (RowLess(left, right, column_))
                  {
                      return !descending_;
                  }
                  if (RowLess(right, left, column_))
                  {
                      return descending_;
                  }
                  return left.pid < right.pid;
              });
}

Column Model::SortColumn() const
{
    return column_;
}

bool Model::Descending() const
{
    return descending_;
}

const std::vector<Row>& Model::Rows() const
{
    return rows_;
}

size_t Model::Cpus() const
{
    return cpu_permille_.size();
}

uint64_t Model::TotalPermille() const
{
    return total_permille_;
}

uint64_t Model::MemoryUsedKilobytes() const
{
    return memory_used_;
}

uint64_t Model::MemoryTotalKilobytes() const
{
    return memory_total_;
}

const Rates& Model::CurrentRates() const
{
    return rates_;
}

const Ring& Model::CpuRing(size_t cpu) const
{
    static const Ring empty;
    return cpu < cpu_rings_.size() ? cpu_rings_[cpu] : empty;
}

const Ring& Model::TotalRing() const
{
    return total_ring_;
}

const Ring& Model::MemoryRing() const
{
    return memory_ring_;
}

const Ring& Model::DiskReadRing() const
{
    return disk_read_ring_;
}

const Ring& Model::DiskWriteRing() const
{
    return disk_write_ring_;
}

const Ring& Model::NetworkReceiveRing() const
{
    return network_receive_ring_;
}

const Ring& Model::NetworkSendRing() const
{
    return network_send_ring_;
}

void Model::Select(uint64_t pid)
{
    selected_ = pid;
    if (!SelectedIndex())
    {
        selected_.reset();
    }
}

void Model::ClearSelection()
{
    selected_.reset();
}

std::optional<uint64_t> Model::SelectedPid() const
{
    return selected_;
}

std::optional<size_t> Model::SelectedIndex() const
{
    if (!selected_)
    {
        return std::nullopt;
    }
    for (size_t index = 0; index < rows_.size(); ++index)
    {
        if (rows_[index].pid == *selected_)
        {
            return index;
        }
    }
    return std::nullopt;
}

} // namespace FeatherOS::TasksApp
