#include "kernel/splash/player.h"

namespace FeatherOS::Splash
{

using BootPicture::LastSample;
using BootPicture::Stage;
using BootPicture::State;

namespace
{

// Longest duration taken into NextDrawAt, so four times it cannot wrap.
constexpr uint64_t LongestDrawUs = uint64_t{1} << 40;

} // namespace

const char* EndName(End end)
{
    switch (end)
    {
    case End::None:
        return "none";
    case End::Console:
        return "console";
    case End::Owner:
        return "owner";
    case End::Switch:
        return "switch";
    case End::Stall:
        return "stall";
    case End::Failure:
        return "failure";
    }
    return "unknown";
}

uint64_t NextDrawAt(uint64_t drawn_at_ms, uint64_t duration_us)
{
    const uint64_t d = duration_us > LongestDrawUs ? LongestDrawUs : duration_us;
    constexpr uint64_t sample_us = uint64_t{BootPicture::SampleMs} * 1000;
    const uint64_t samples = (4 * d + sample_us - 1) / sample_us;
    return drawn_at_ms + samples * BootPicture::SampleMs;
}

void Player::Prepare()
{
    if (m_phase == Phase::Off)
    {
        *this = Player();
        m_phase = Phase::Prepared;
    }
}

bool Player::Start(uint32_t track_width)
{
    if (m_phase != Phase::Prepared || m_have_file)
    {
        return false;
    }
    m_have_file = true;
    m_track = track_width;
    return true;
}

uint64_t Player::Clamp(uint64_t now_ms)
{
    if (now_ms > m_now_ms)
    {
        m_now_ms = now_ms;
    }
    return m_now_ms;
}

uint32_t Player::BarAt(uint64_t now_ms) const
{
    if (!m_clock)
    {
        return 0;
    }
    return BootPicture::BarWidth(m_track, m_bar_from, m_stage, m_full, now_ms - m_bar_start_ms);
}

// A new target begins from the width the bar has at that moment, as a CSS transition does.
void Player::Rebase(uint64_t now_ms)
{
    m_bar_from = BarAt(now_ms);
    m_bar_start_ms = now_ms;
}

void Player::StageReached(Stage stage, uint64_t now_ms)
{
    if (m_phase == Phase::Off || stage <= m_stage)
    {
        return;
    }
    if (m_clock)
    {
        const uint64_t now = Clamp(now_ms);
        Rebase(now);
        m_event_ms = now;
    }
    m_stage = stage;
}

void Player::TextWanted(uint64_t now_ms)
{
    if (m_phase == Phase::Off || m_text)
    {
        return;
    }
    m_text = true;
    if (m_clock)
    {
        const uint64_t now = Clamp(now_ms);
        Rebase(now);
        m_event_ms = now;
    }
    m_full = true;
}

void Player::OwnerArrived(uint64_t now_ms)
{
    if (m_phase == Phase::Off || m_owner)
    {
        return;
    }
    m_owner = true;
    if (m_clock)
    {
        const uint64_t now = Clamp(now_ms);
        Rebase(now);
        m_event_ms = now;
    }
    m_stage = Stage::Desktop;
    m_full = true;
}

void Player::OwnerGone(uint64_t now_ms)
{
    if (m_phase == Phase::Off || !m_owner)
    {
        return;
    }
    m_owner = false;
    if (m_clock)
    {
        m_event_ms = Clamp(now_ms);
    }
}

void Player::Failed()
{
    if (m_phase != Phase::Off)
    {
        m_failed = true;
    }
}

void Player::Switched()
{
    if (m_phase != Phase::Off)
    {
        m_switched = true;
    }
}

Tick Player::Advance(uint64_t now_ms)
{
    if (m_phase == Phase::Off)
    {
        return Tick{State{0, 0, Stage::Processors}, End::None};
    }
    if (!m_clock && m_have_file)
    {
        m_clock = true;
        m_phase = Phase::Playing;
        m_start_ms = now_ms;
        m_now_ms = now_ms;
        m_event_ms = now_ms;
        m_bar_from = 0;
        m_bar_start_ms = now_ms;
    }
    const uint64_t now = Clamp(now_ms);
    Tick tick{State{0, 0, Stage::Processors}, End::None};
    uint32_t bar = 0;
    if (m_clock)
    {
        const uint64_t sample = (now - m_start_ms) / BootPicture::SampleMs;
        tick.state.sample = sample >= LastSample ? LastSample : static_cast<uint32_t>(sample);
        if (tick.state.sample == LastSample)
        {
            m_phase = Phase::Holding;
        }
        bar = BarAt(now);
        tick.state.bar = bar;
        tick.state.stage = m_stage;
    }
    if (m_end == End::None)
    {
        if (m_failed)
        {
            m_end = End::Failure;
        }
        else if (m_switched)
        {
            m_end = End::Switch;
        }
        else if (m_phase == Phase::Holding && m_full && bar == m_track && m_owner &&
                 !m_hold_owner_end)
        {
            m_end = End::Owner;
        }
        else if (m_phase == Phase::Holding && m_full && bar == m_track && m_text)
        {
            m_end = End::Console;
        }
        else if (m_phase == Phase::Holding && now - m_event_ms >= m_stall_ms)
        {
            m_end = End::Stall;
        }
    }
    tick.end = m_end;
    return tick;
}

void Player::Ended()
{
    m_phase = Phase::Off;
    m_end = End::None;
    m_clock = false;
    m_have_file = false;
}

} // namespace FeatherOS::Splash
