#ifndef FEATHEROS_USER_APPS_TASKS_MODEL_H
#define FEATHEROS_USER_APPS_TASKS_MODEL_H

#include "user/apps/tasks/samples.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::TasksApp
{

constexpr size_t GraphPoints = 40;
constexpr uint64_t PageKilobytes = 4;

// The last GraphPoints values, oldest first.
class Ring
{
public:
    void Push(uint64_t value);
    void Clear();
    size_t Size() const;
    uint64_t At(size_t index) const;

private:
    uint64_t values_[GraphPoints] = {};
    size_t first_ = 0;
    size_t size_ = 0;
};

enum class Column : uint8_t
{
    Name,
    Pid,
    User,
    Cpu,
    Memory,
    State,
};

struct Row
{
    uint64_t pid;
    uint64_t parent;
    uint64_t user_id;
    std::string name;
    std::string user;
    char state;
    // CPU in tenths of a percent of one CPU.
    uint64_t cpu_permille;
    uint64_t memory_kilobytes;
    uint64_t threads;
    // When the process started, on the kernel's clock: with the ID it says which process.
    uint64_t start_milliseconds = 0;
    // The session's file portal, which End Task refuses.
    bool file_portal = false;
};

// Bytes a second; a counter that went backwards (a disk removed) gives zero.
struct Rates
{
    uint64_t disk_read;
    uint64_t disk_write;
    uint64_t network_receive;
    uint64_t network_send;
};

// What two samples say. With no earlier sample every share and rate is zero.
struct Step
{
    std::vector<Row> rows;
    std::vector<uint64_t> cpu_permille;
    uint64_t total_permille = 0;
    uint64_t memory_used_kilobytes = 0;
    uint64_t memory_total_kilobytes = 0;
    Rates rates = {};
};

using UserNames = std::function<std::string(uint64_t user_id)>;

// "running", "sleeping", "stopped" or "zombie", as /proc/<pid>/status says.
const char* StateWord(char state);

Step ComputeStep(const Sample* previous, const Sample& current, const UserNames& names);

// Smaller first for the column; equal rows are not ordered here (Model breaks ties by ID).
bool RowLess(const Row& left, const Row& right, Column column);

class Model
{
public:
    explicit Model(UserNames names);

    void Feed(const Sample& sample);

    // Sorting is by ID inside equal keys whichever way the column goes, so rows do not jump.
    void SortBy(Column column, bool descending);
    Column SortColumn() const;
    bool Descending() const;

    const std::vector<Row>& Rows() const;
    size_t Cpus() const;
    uint64_t TotalPermille() const;
    uint64_t MemoryUsedKilobytes() const;
    uint64_t MemoryTotalKilobytes() const;
    const Rates& CurrentRates() const;

    const Ring& CpuRing(size_t cpu) const;
    const Ring& TotalRing() const;
    const Ring& MemoryRing() const;
    const Ring& DiskReadRing() const;
    const Ring& DiskWriteRing() const;
    const Ring& NetworkReceiveRing() const;
    const Ring& NetworkSendRing() const;

    // The selection is a process ID; it ends with the process, so a reused ID is not selected.
    void Select(uint64_t pid);
    void ClearSelection();
    std::optional<uint64_t> SelectedPid() const;
    std::optional<size_t> SelectedIndex() const;

private:
    void Sort();

    UserNames names_;
    std::optional<Sample> previous_;
    std::vector<Row> rows_;
    std::vector<uint64_t> cpu_permille_;
    uint64_t total_permille_ = 0;
    uint64_t memory_used_ = 0;
    uint64_t memory_total_ = 0;
    Rates rates_ = {};
    Column column_ = Column::Cpu;
    bool descending_ = true;
    std::optional<uint64_t> selected_;
    std::vector<Ring> cpu_rings_;
    Ring total_ring_;
    Ring memory_ring_;
    Ring disk_read_ring_;
    Ring disk_write_ring_;
    Ring network_receive_ring_;
    Ring network_send_ring_;
};

} // namespace FeatherOS::TasksApp

#endif
