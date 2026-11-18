#include "../Source/SpatialMix.h"
#include <cmath>
#include <cstdlib>
#include <iostream>

void require (bool condition, const char* message)
{
    if (! condition)
    {
        std::cerr << message << '\n';
        std::exit (1);
    }
}

bool near (float a, float b) { return std::abs (a - b) < 0.00001f; }

int main()
{
    constexpr int frames = 3;
    std::array<std::array<float, frames>, 12> input {};
    std::array<std::array<float, frames>, 16> output {};
    std::array<const float*, 12> inputs;
    std::array<float*, 16> outputs;
    std::array<float, 12> gains;
    std::array<int, 16> mapping;
    gains.fill (1);
    mapping.fill (-1);
    for (int ch = 0; ch < 12; ++ch)
    {
        inputs[ch] = input[ch].data();
        mapping[ch] = ch;
    }
    for (int ch = 0; ch < 16; ++ch)
        outputs[ch] = output[ch].data();

    auto render = [&] (bool phantom, bool headphones)
    {
        spatialMix::render (inputs.data(), 12, outputs.data(), 16, frames, mapping, gains, phantom, headphones);
    };

    // Isolated center must reach both fronts and Mackie, with physical center silent.
    input[2].fill (1);
    render (true, true);
    const auto folded = spatialMix::centerGain * spatialMix::headroomGain;
    for (int frame = 0; frame < frames; ++frame)
    {
        require (near (output[0][frame], folded) && near (output[1][frame], folded), "center fold");
        require (output[2][frame] == 0, "center output must be silent");
        require (near (output[14][frame], folded) && near (output[15][frame], folded), "headphones include center");
    }

    // All channels at full scale: coherent summation retains headroom and relative gains.
    for (auto& channel : input) channel.fill (1);
    render (true, true);
    require (near (output[0][0], (1 + spatialMix::centerGain) * spatialMix::headroomGain), "front sum");
    for (int ch = 0; ch < 16; ++ch)
        require (std::abs (output[ch][0]) <= 1, "unity-trim full-scale mix clips");
    for (int ch = 3; ch < 12; ++ch)
        require (near (output[ch][0], spatialMix::headroomGain), "surround/LFE balance");

    // Bypass restores direct routing and the original headphone average.
    input[0] = { 1, -1, 0.5f };
    input[1] = { -1, 1, 0.5f };
    render (false, true);
    require (output[0] == input[0] && output[1] == input[1] && output[2] == input[2], "bypass routing");
    require ((output[14] == std::array<float, frames> { 0, 0, 0.5f }), "bypass headphone average");
    require (output[15] == output[14], "headphone duplication");

    // Trims precede folding; routing follows logical channels even with arbitrary mappings.
    gains[0] = 0.5f;
    gains[2] = 0.25f;
    mapping[0] = 2;
    mapping[5] = 0;
    mapping[14] = 3;
    mapping[15] = 99;
    render (true, false);
    require (output[0][0] == 0, "remapped center must be silent");
    require (near (output[5][0], (0.5f + 0.25f * spatialMix::centerGain) * spatialMix::headroomGain), "trim/remap");
    require (near (output[14][0], spatialMix::headroomGain), "headphone off releases output 15");
    require (output[15][0] == 0, "invalid route must be silent");

    // Missing center still passes L/R with consistent headroom. Null/short devices are safe.
    inputs[2] = nullptr;
    render (true, false);
    require (near (output[5][0], 0.5f * spatialMix::headroomGain), "missing center");
    outputs[5] = nullptr;
    render (true, true);
    spatialMix::render (nullptr, 0, outputs.data(), 16, frames, mapping, gains, true, true);
    require (output[14][0] == 0 && output[15][0] == 0, "missing inputs must produce silence");
    spatialMix::render (inputs.data(), 2, outputs.data(), 2, frames, mapping, gains, true, true);
    spatialMix::render (nullptr, 0, nullptr, 0, frames, mapping, gains, true, true);
    // Independent sums replace only physical outputs 3/4; disabling restores their routes.
    for (int ch = 0; ch < 12; ++ch) inputs[ch] = input[ch].data();
    for (int ch = 0; ch < 16; ++ch) outputs[ch] = output[ch].data();
    for (auto& channel : input) channel.fill (0);
    input[0].fill (0.8f);
    input[1].fill (-0.2f);
    input[2].fill (0.6f);
    input[3].fill (-0.7f);
    gains.fill (1);
    gains[0] = 0.5f;
    gains[1] = 0.25f;
    mapping.fill (-1);
    mapping[2] = 3;
    mapping[3] = 2;
    for (bool phantom : { false, true })
        for (int flags = 0; flags < 4; ++flags)
        {
            spatialMix::render (inputs.data(), 12, outputs.data(), 16, frames, mapping, gains,
                                phantom, true, (flags & 1) != 0, (flags & 2) != 0);
            const float sum = phantom ? (0.175f + 0.6f * spatialMix::centerGain) * spatialMix::headroomGain : 0.175f;
            const float original3 = -0.7f * (phantom ? spatialMix::headroomGain : 1.0f);
            const float original4 = phantom ? 0 : 0.6f;
            for (int frame = 0; frame < frames; ++frame)
            {
                require (near (output[2][frame], (flags & 1) ? sum : original3), "output 3 independent sum/restore");
                require (near (output[3][frame], (flags & 2) ? sum : original4), "output 4 independent sum/restore");
                require (near (output[14][frame], sum) && near (output[15][frame], sum), "speaker sums coexist with HP2");
                require (output[0][frame] == 0 && output[4][frame] == 0, "sums leave unrelated routes unchanged");
            }
        }
    spatialMix::render (inputs.data(), 12, outputs.data(), 3, frames, mapping, gains, false, false, true, true);
    require (near (output[2][0], 0.175f), "output 3 sum works on short devices without HP2");
    outputs[2] = nullptr;
    spatialMix::render (nullptr, 0, outputs.data(), 4, frames, mapping, gains, true, false, true, true);
    require (output[3][0] == 0, "sum with missing inputs produces silence and tolerates null output");
    std::cout << "Spatial mix checks passed\n";
}
