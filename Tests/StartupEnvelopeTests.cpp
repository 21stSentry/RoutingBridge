#include "../Source/StartupEnvelope.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

void require (bool condition, const char* message)
{
    if (! condition) { std::cerr << message << '\n'; std::exit (1); }
}

int main()
{
    StartupEnvelope envelope;
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const int duration = (int) (rate * 0.1);
        const int total = duration * 2 + 256;
        std::vector<float> left ((size_t) total, 1.0f), right ((size_t) total, -0.5f);
        envelope.reset (rate);
        // Cross callback boundaries, including a null device channel.
        for (int position = 0; position < total; position += 127)
        {
            std::array<float*, 3> output { left.data() + position, nullptr, right.data() + position };
            envelope.process (output.data(), 3, std::min (127, total - position));
        }
        for (int i = 0; i < total; ++i)
        {
            require (right[(size_t) i] == left[(size_t) i] * -0.5f, "shared gain preserves channel balance");
            if (i <= duration) require (left[(size_t) i] == 0, "startup settles in silence");
            else if (i >= 2 * duration) require (left[(size_t) i] == 1, "steady state reaches unity");
            if (i > 0)
            {
                const auto step = left[(size_t) i] - left[(size_t) i - 1];
                require (step >= 0 && step <= 1.0f / (float) duration + 0.000001f, "fade is monotonic without block discontinuities");
            }
        }
    }
    envelope.reset (48000);
    float sample = 1;
    float* output = &sample;
    envelope.process (&output, 1, 1);
    require (sample == 0, "device restart resets envelope");
    envelope.process (nullptr, 0, 100);
    std::cout << "Startup envelope checks passed\n";
}
