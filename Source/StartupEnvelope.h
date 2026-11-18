#pragma once

#include <algorithm>
#include <cmath>

// Audio-thread-only state. Settle for 100 ms, then fade all outputs over 100 ms.
class StartupEnvelope
{
public:
    void reset (double sampleRate)
    {
        const auto rate = std::isfinite (sampleRate) && sampleRate > 0 ? sampleRate : 48000.0;
        settlingFrames = rampFrames = std::max (1, (int) (rate * 0.1));
        rampPosition = 0;
    }

    void process (float* const* outputs, int channels, int frames)
    {
        for (int frame = 0; frame < frames; ++frame)
        {
            float gain = 1.0f;
            if (settlingFrames > 0)
            {
                --settlingFrames;
                gain = 0.0f;
            }
            else if (rampPosition < rampFrames)
                gain = (float) rampPosition++ / (float) rampFrames;
            for (int ch = 0; ch < channels; ++ch)
                if (outputs[ch] != nullptr)
                {
                    if (gain == 0.0f) outputs[ch][frame] = 0.0f;
                    else outputs[ch][frame] *= gain;
                }
        }
    }

private:
    int settlingFrames = 4800, rampFrames = 4800, rampPosition = 0;
};
