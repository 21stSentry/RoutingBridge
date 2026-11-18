#include "../Driver/LoopbackBuffer.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

void require (bool ok, const char* message)
{
    if (! ok) { std::cerr << message << '\n'; std::exit (1); }
}

int main()
{
    using namespace routingbridge;
    auto buffer = std::make_unique<LoopbackBuffer>();
    constexpr unsigned frames = 256;
    std::vector<float> input (frames * channels), output (input.size()), second (input.size());
    for (size_t i = 0; i < input.size(); ++i) input[i] = static_cast<float> (i) / 4096;

    buffer->read (loopbackDelay, output.data(), frames);
    require (std::all_of (output.begin(), output.end(), [] (float x) { return x == 0; }), "initial silence");
    buffer->write (0, input.data(), frames);
    buffer->read (loopbackDelay, output.data(), frames);
    buffer->read (loopbackDelay, second.data(), frames);
    require (output == input && second == input, "16-channel loopback and independent readers");

    // Partial blocks, ring wrap and stale timestamp rejection.
    buffer->write (LoopbackBuffer::capacity - 100, input.data(), frames);
    buffer->read (LoopbackBuffer::capacity - 100 + loopbackDelay, output.data(), frames);
    require (output == input, "ring wrap");
    buffer->read (loopbackDelay, output.data(), 100);
    require (std::all_of (output.begin(), output.begin() + 100 * channels, [] (float x) { return x == 0; }), "overwritten audio replayed");
    buffer->read (-1, output.data(), frames);
    require (std::all_of (output.begin(), output.end(), [] (float x) { return x == 0; }), "negative timestamps");
    buffer->read (std::numeric_limits<double>::quiet_NaN(), output.data(), frames);
    require (std::all_of (output.begin(), output.end(), [] (float x) { return x == 0; }), "invalid timestamps");
    buffer->reset();
    buffer->read (LoopbackBuffer::capacity - 100 + loopbackDelay, output.data(), frames);
    require (std::all_of (output.begin(), output.end(), [] (float x) { return x == 0; }), "restart retained audio");

    // Race writer against two readers while repeatedly overwriting the same slots.
    // A read may produce silence when overtaken, but never a torn multichannel frame.
    std::atomic<bool> running { true };
    auto reader = [&]
    {
        std::array<float, channels> frame;
        for (unsigned pass = 0; pass < 200000; ++pass)
        {
            const auto time = (pass % 10000) * LoopbackBuffer::capacity;
            buffer->read (time + loopbackDelay, frame.data(), 1);
            for (auto sample : frame)
                require (sample == frame[0], "torn frame during concurrent overwrite");
        }
    };
    std::thread writer ([&]
    {
        std::array<float, channels> frame;
        unsigned pass = 0;
        while (running.load())
        {
            frame.fill (static_cast<float> (pass + 1));
            buffer->write (static_cast<double> (pass) * LoopbackBuffer::capacity, frame.data(), 1);
            ++pass;
        }
    });
    std::thread first (reader), other (reader);
    first.join(); other.join(); running.store (false); writer.join();
    std::cout << "Loopback buffer checks passed\n";
}
