#pragma once

// Home MOTU routing: Computer 15/16 -> Headphone 2 -> Mackie.
// Apply the logical front-channel trims, then duplicate the mono average.
inline void renderHeadphoneFeed (const float* const* inputs, int inputChannels,
                                 float* const* outputs, int outputChannels, int frames,
                                 float leftGain, float rightGain)
{
    if (inputChannels < 2 || outputChannels < 16 || inputs[0] == nullptr || inputs[1] == nullptr)
        return;

    for (int i = 0; i < frames; ++i)
    {
        const float mono = (inputs[0][i] * leftGain + inputs[1][i] * rightGain) * 0.5f;
        if (outputs[14] != nullptr)
            outputs[14][i] = mono;
        if (outputs[15] != nullptr)
            outputs[15][i] = mono;
    }
}
