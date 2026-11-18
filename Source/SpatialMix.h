#pragma once

#include <array>

namespace spatialMix
{
constexpr int inputCount = 12;
constexpr int outputCount = 16;
constexpr float centerGain = 0.707945784f; // -3 dB per front speaker
constexpr float headroomGain = 0.501187234f; // -6 dB across the entire phantom mix

// Processes logical speaker channels before mapping them to physical outputs.
// No allocation, locks, or device/UI access occurs on the audio thread.
inline void render (const float* const* inputs, int numInputs,
                    float* const* outputs, int numOutputs, int frames,
                    const std::array<int, outputCount>& mapping,
                    const std::array<float, inputCount>& gains,
                    bool phantomCenter, bool headphoneFeed,
                    bool lrSumTo3 = false, bool lrSumTo4 = false)
{
    for (int frame = 0; frame < frames; ++frame)
    {
        std::array<float, inputCount> logical {};
        for (int ch = 0; ch < inputCount && ch < numInputs; ++ch)
            if (inputs[ch] != nullptr)
                logical[static_cast<std::size_t> (ch)] = inputs[ch][frame] * gains[static_cast<std::size_t> (ch)];

        if (phantomCenter)
        {
            const float center = logical[2] * centerGain;
            logical[0] += center;
            logical[1] += center;
            logical[2] = 0.0f;
            for (auto& sample : logical)
                sample *= headroomGain;
        }

        for (int out = 0; out < outputCount && out < numOutputs; ++out)
        {
            if (outputs[out] == nullptr)
                continue;
            const int source = mapping[static_cast<std::size_t> (out)];
            float sample = source >= 0 && source < inputCount ? logical[static_cast<std::size_t> (source)] : 0.0f;
            if ((out == 2 && lrSumTo3) || (out == 3 && lrSumTo4)
                || (headphoneFeed && numOutputs >= outputCount && out >= 14))
                sample = (logical[0] + logical[1]) * 0.5f;
            outputs[out][frame] = sample;
        }
    }
}
}
