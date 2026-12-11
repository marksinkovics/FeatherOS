#include "user/apps/tasks/sampler.h"

namespace FeatherOS::TasksApp
{

Sampler::Sampler(SamplerHost& host, Model& model) : host_(host), model_(model) {}

bool Sampler::Frame(uint64_t now_ms)
{
    bool fed = false;
    // A clock that went backwards counts as due, so the graphs do not freeze.
    if (!last_ || now_ms < *last_ || now_ms - *last_ >= SamplePeriodMs)
    {
        Sample sample;
        ++reads_;
        if (host_.Read(&sample))
        {
            model_.Feed(sample);
            fed = true;
        }
        last_ = now_ms;
    }
    if (!armed_)
    {
        armed_ = true;
        const uint64_t remaining = SamplePeriodMs - (now_ms - *last_);
        host_.After(static_cast<uint32_t>(remaining));
    }
    return fed;
}

void Sampler::Elapsed()
{
    armed_ = false;
    host_.RequestFrame();
}

uint64_t Sampler::Reads() const
{
    return reads_;
}

bool Sampler::Armed() const
{
    return armed_;
}

} // namespace FeatherOS::TasksApp
