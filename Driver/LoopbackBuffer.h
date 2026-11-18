#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>

namespace routingbridge
{
constexpr unsigned channels = 16;
constexpr unsigned sampleRate = 48000;
constexpr unsigned loopbackDelay = 2048;

// Absolute sample-time addressing supports independent readers without consuming
// the buffer. Per-frame tags prevent replay of old audio after wrap or dropout.
// Atomic sample bits make concurrent overwrite/read well-defined in C++.
class LoopbackBuffer
{
public:
    static constexpr unsigned capacity = 16384;
    static_assert (std::atomic<std::uint32_t>::is_always_lock_free);
    static_assert (std::atomic<std::uint64_t>::is_always_lock_free);

    void reset()
    {
        for (auto& frame : buffer)
            frame.tag.store (0);
    }

    void write (double timestamp, const float* samples, unsigned frames)
    {
        if (! validTime (timestamp))
            return;
        const auto start = static_cast<std::uint64_t> (timestamp);
        for (unsigned f = 0; f < frames; ++f)
        {
            const auto time = start + f;
            auto& slot = buffer[time % capacity];
            slot.tag.store (0);
            for (unsigned ch = 0; ch < channels; ++ch)
                slot.samples[ch].store (std::bit_cast<std::uint32_t> (samples[f * channels + ch]));
            slot.tag.store (time + 1);
        }
    }

    void read (double timestamp, float* samples, unsigned frames) const
    {
        for (unsigned f = 0; f < frames; ++f)
        {
            std::array<float, channels> frame {};
            const double requested = timestamp + f - loopbackDelay;
            if (validTime (requested))
            {
                const auto time = static_cast<std::uint64_t> (requested);
                const auto& slot = buffer[time % capacity];
                if (slot.tag.load() == time + 1)
                {
                    for (unsigned ch = 0; ch < channels; ++ch)
                        frame[ch] = std::bit_cast<float> (slot.samples[ch].load());
                    if (slot.tag.load() != time + 1)
                        frame.fill (0);
                }
            }
            for (unsigned ch = 0; ch < channels; ++ch)
                samples[f * channels + ch] = frame[ch];
        }
    }

private:
    static bool validTime (double time)
    {
        return std::isfinite (time) && time >= 0 && time < 0x1p52 && time == std::floor (time);
    }
    struct Frame
    {
        std::atomic<std::uint64_t> tag { 0 };
        std::array<std::atomic<std::uint32_t>, channels> samples {};
    };
    std::array<Frame, capacity> buffer {};
};
}
