#include "../Source/HeadphoneFeed.h"
#include <array>
#include <cassert>

int main()
{
    const float left[] { 1.0f, -1.0f, 0.5f };
    const float right[] { -1.0f, 1.0f, 0.5f };
    const float* inputs[] { left, right };
    std::array<std::array<float, 3>, 16> samples;
    std::array<float*, 16> outputs;
    for (int ch = 0; ch < 16; ++ch)
    {
        samples[ch].fill (0.25f);
        outputs[ch] = samples[ch].data();
    }

    renderHeadphoneFeed (inputs, 2, outputs.data(), 16, 3, 1.0f, 1.0f);
    for (int ch = 0; ch < 14; ++ch)
        for (float sample : samples[ch])
            assert (sample == 0.25f);
    assert ((samples[14] == std::array<float, 3> { 0, 0, 0.5f }));
    assert (samples[15] == samples[14]);

    renderHeadphoneFeed (inputs, 2, outputs.data(), 16, 3, 0.5f, 1.0f);
    assert ((samples[14] == std::array<float, 3> { -0.25f, 0.25f, 0.375f }));
    assert (samples[15] == samples[14]);

    // Short devices and unavailable channels must not be dereferenced or written.
    const auto before = samples;
    renderHeadphoneFeed (nullptr, 0, nullptr, 0, 3, 1, 1);
    renderHeadphoneFeed (inputs, 1, outputs.data(), 16, 3, 1, 1);
    renderHeadphoneFeed (inputs, 2, outputs.data(), 15, 3, 1, 1);
    const float* missing[] { left, nullptr };
    renderHeadphoneFeed (missing, 2, outputs.data(), 16, 3, 1, 1);
    assert (samples == before);

    outputs[14] = nullptr;
    renderHeadphoneFeed (inputs, 2, outputs.data(), 16, 3, 1, 1);
    assert ((samples[15] == std::array<float, 3> { 0, 0, 0.5f }));
}
