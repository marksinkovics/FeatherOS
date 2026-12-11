#ifndef FEATHEROS_USER_APPS_TASKS_SAMPLER_H
#define FEATHEROS_USER_APPS_TASKS_SAMPLER_H

#include "user/apps/tasks/model.h"
#include "user/apps/tasks/samples.h"

#include <stdint.h>

#include <optional>

namespace FeatherOS::TasksApp
{

constexpr uint64_t SamplePeriodMs = 1000;

class Source
{
public:
    virtual ~Source() = default;
    virtual bool Read(Sample* sample) = 0;

protected:
    Source() = default;
    Source(const Source&) = default;
    Source& operator=(const Source&) = default;
};

// What the sampler needs of its window.
class SamplerHost : public Source
{
public:
    // Calls Sampler::Elapsed once, `delay_ms` from now.
    virtual void After(uint32_t delay_ms) = 0;
    // Asks the window for a frame; Sampler::Frame is called when it comes, not before.
    virtual void RequestFrame() = 0;
};

// Design M44 D33, I21. Files are read only inside Frame, so a window that gets no frame reads
// nothing, and its one timer fires once and then waits for the frame it asked for: while that
// frame is outstanding nothing is armed.
class Sampler
{
public:
    Sampler(SamplerHost& host, Model& model);

    // The window's frame at `now_ms`. Reads and feeds the model when a period has passed since the
    // last read, and arms the timer if none is armed. Returns true when the model got a sample.
    bool Frame(uint64_t now_ms);
    // The timer. Asks for a frame and does nothing else.
    void Elapsed();

    uint64_t Reads() const;
    bool Armed() const;

private:
    SamplerHost& host_;
    Model& model_;
    std::optional<uint64_t> last_;
    bool armed_ = false;
    uint64_t reads_ = 0;
};

} // namespace FeatherOS::TasksApp

#endif
