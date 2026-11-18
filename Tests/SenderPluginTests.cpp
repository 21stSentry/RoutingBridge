#include "../Sender/SenderProcessor.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

namespace
{
int failures = 0;
void check (bool ok, const char* what)
{
    if (! ok) { std::printf ("FAIL: %s\n", what); ++failures; }
}
constexpr int channels = 12;
float value (int ch) { return 0.04f * float (ch + 1); }

// Drives the real plugin processor with odd host block sizes (as hosts do) and
// verifies every channel arrives intact at the Network-input receiver.
void endToEnd (const juce::AudioChannelSet& layout, int hostBlock)
{
    const int port = 47130;
    networkAudio::Receiver rx;
    check (rx.start (port, channels, 48000.0, 256, 0.1), "receiver starts");

    SenderProcessor plugin;
    juce::AudioProcessor::BusesLayout busLayout;
    busLayout.inputBuses.add (layout);
    busLayout.outputBuses.add (layout);
    check (plugin.setBusesLayout (busLayout), "plugin accepts 12-channel layout");
    plugin.setPlayConfigDetails (channels, channels, 48000.0, hostBlock);
    plugin.prepareToPlay (48000.0, hostBlock);
    plugin.setDestination ("127.0.0.1", port);
    check (plugin.startStreaming().isEmpty(), "plugin starts streaming");

    juce::AudioBuffer<float> hostBuf (channels, hostBlock);
    std::vector<std::vector<float>> out (channels, std::vector<float> (256));
    std::vector<float*> outPtrs;
    for (auto& v : out) outPtrs.push_back (v.data());

    const double seconds = 5.0;
    const long hostBlocks = long (seconds * 48000.0 / hostBlock);
    auto next = std::chrono::steady_clock::now();
    const auto hostPeriod = std::chrono::duration<double> (hostBlock / 48000.0);
    double rxOwed = 0; // receiver pulls 256-frame blocks at the matching rate
    long bad = 0, measured = 0;
    bool passthroughOk = true;
    juce::MidiBuffer midi;
    for (long b = 0; b < hostBlocks; ++b)
    {
        for (int ch = 0; ch < channels; ++ch)
            juce::FloatVectorOperations::fill (hostBuf.getWritePointer (ch), value (ch), hostBlock);
        plugin.processBlock (hostBuf, midi);
        for (int ch = 0; ch < channels; ++ch)
            passthroughOk = passthroughOk && std::abs (hostBuf.getSample (ch, hostBlock - 1) - value (ch)) < 1e-6f;

        rxOwed += hostBlock;
        while (rxOwed >= 256)
        {
            rxOwed -= 256;
            const bool got = rx.process (outPtrs.data(), channels, 256);
            if (b > hostBlocks / 2)
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < 256; ++i, ++measured)
                        if (! got || std::abs (out[ch][i] - value (ch)) > 0.01f)
                            ++bad;
        }
        next += std::chrono::duration_cast<std::chrono::steady_clock::duration> (hostPeriod);
        std::this_thread::sleep_until (next);
    }
    check (passthroughOk, "plugin passes audio through unchanged");
    check (measured > 0 && bad == 0, "all 12 channels arrive intact via plugin");
    std::printf ("plugin block %d: %ld/%ld bad samples, %llu packets\n", hostBlock, bad, measured,
                 (unsigned long long) plugin.packetsSent());

    // state round trip
    plugin.setDestination ("10.1.2.3", 50000);
    juce::MemoryBlock state;
    plugin.getStateInformation (state);
    SenderProcessor restored;
    restored.setStateInformation (state.getData(), (int) state.getSize());
    check (restored.getHost() == "10.1.2.3" && restored.getPort() == 50000, "state saves host and port");
    plugin.stopStreaming();
    rx.stop();
    check (! plugin.isStreaming(), "plugin stops");
}

void badInputs()
{
    SenderProcessor plugin;
    plugin.prepareToPlay (48000.0, 256);
    plugin.setDestination ("not an ip!", 47100);
    check (! plugin.startStreaming().isEmpty() && ! plugin.isStreaming(), "bad address fails cleanly");
    juce::MemoryBlock junk;
    junk.append ("garbage", 7);
    plugin.setStateInformation (junk.getData(), (int) junk.getSize());
    check (plugin.getPort() == 47100, "garbage state ignored");
    check (! plugin.isBusesLayoutSupported ([] { juce::AudioProcessor::BusesLayout l; l.inputBuses.add (juce::AudioChannelSet::stereo()); l.outputBuses.add (juce::AudioChannelSet::stereo()); return l; }()),
           "stereo layout rejected");
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    badInputs();
    endToEnd (juce::AudioChannelSet::create7point1point4(), 480);
    endToEnd (juce::AudioChannelSet::discreteChannels (channels), 333);
    std::printf (failures == 0 ? "SenderPluginTests passed\n" : "SenderPluginTests FAILED\n");
    return failures == 0 ? 0 : 1;
}
