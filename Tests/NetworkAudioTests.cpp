#include "../Source/NetworkAudio.h"

#include <cmath>
#include <cstdio>
#include <thread>
#include <random>
#include <vector>

namespace
{
int failures = 0;
void check (bool ok, const char* what)
{
    if (! ok) { std::printf ("FAIL: %s\n", what); ++failures; }
}

constexpr int channels = 12;
constexpr int block = 256;
constexpr double rate = 48000.0;

float channelValue (int ch) { return 0.05f * float (ch + 1); }

// Real-time loopback: constant per-channel values must arrive on the right
// channel, with no dropouts once the stream has locked.
void loopback (int port, double seconds, double latency)
{
    networkAudio::Receiver rx;
    networkAudio::Sender tx;
    check (rx.start (port, channels, rate, block, latency), "receiver starts");
    check (tx.start ("127.0.0.1", port, channels, rate, block, 4000), "sender starts");

    std::vector<std::vector<float>> in (channels, std::vector<float> (block));
    std::vector<std::vector<float>> out (channels, std::vector<float> (block));
    std::vector<const float*> inPtrs;
    std::vector<float*> outPtrs;
    for (int c = 0; c < channels; ++c)
    {
        std::fill (in[c].begin(), in[c].end(), channelValue (c));
        inPtrs.push_back (in[c].data());
        outPtrs.push_back (out[c].data());
    }

    const int blocks = int (seconds * rate / block);
    const auto period = std::chrono::duration<double> (block / rate);
    auto next = std::chrono::steady_clock::now();
    long bad = 0, measured = 0;
    bool locked = false;

    for (int b = 0; b < blocks; ++b)
    {
        tx.process (inPtrs.data(), channels, block);
        const bool got = rx.process (outPtrs.data(), channels, block);
        if (b > blocks / 2) // measure the second half only
        {
            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < block; ++i, ++measured)
                    if (! got || std::abs (out[c][i] - channelValue (c)) > 0.01f)
                        ++bad;
        }
        if (got) locked = true;
        next += std::chrono::duration_cast<std::chrono::steady_clock::duration> (period);
        std::this_thread::sleep_until (next);
    }

    check (locked, "stream locked and delivered audio");
    check (measured > 0 && bad == 0, "no wrong or missing samples after lock");
    check (rx.stats.packetsIn > 0 && tx.stats.packetsOut > 0, "packets flowed");
    std::printf ("loopback port %d: %ld/%ld bad samples, in=%llu out=%llu underruns=%llu loops=%llu\n", port, bad, measured,
                 (unsigned long long) rx.stats.packetsIn.load(), (unsigned long long) tx.stats.packetsOut.load(),
                 (unsigned long long) rx.stats.underruns.load(), (unsigned long long) tx.stats.pumpLoops.load());
    tx.stop();
    rx.stop();
}

// UDP relay that drops a fraction of sender->receiver packets (replies pass through).
class LossyRelay : public juce::Thread
{
public:
    LossyRelay (int facePort, int targetPort, double lossRate)
        : juce::Thread ("lossy relay"), target (targetPort), loss (lossRate)
    {
        faceSender.bindToPort (facePort);
        faceReceiver.bindToPort (0);
        startThread();
    }
    ~LossyRelay() override { stopThread (2000); }
    std::atomic<long> dropped { 0 }, forwarded { 0 };

private:
    void run() override
    {
        std::vector<char> buf (8192);
        std::mt19937 rng (1234);
        std::uniform_real_distribution<double> dist (0.0, 1.0);
        juce::String senderIp; int senderPort = 0;
        while (! threadShouldExit())
        {
            bool idle = true;
            if (faceSender.waitUntilReady (true, 0) > 0)
            {
                juce::String ip; int port = 0;
                const int n = faceSender.read (buf.data(), (int) buf.size(), false, ip, port);
                if (n > 0)
                {
                    idle = false;
                    senderIp = ip; senderPort = port;
                    if (dist (rng) < loss) ++dropped;
                    else { faceReceiver.write ("127.0.0.1", target, buf.data(), n); ++forwarded; }
                }
            }
            if (faceReceiver.waitUntilReady (true, 0) > 0)
            {
                juce::String ip; int port = 0;
                const int n = faceReceiver.read (buf.data(), (int) buf.size(), false, ip, port);
                if (n > 0 && senderPort != 0)
                {
                    idle = false;
                    faceSender.write (senderIp, senderPort, buf.data(), n);
                }
            }
            if (idle) juce::Thread::sleep (1);
        }
    }
    juce::DatagramSocket faceSender { false }, faceReceiver { false };
    int target;
    double loss;
};

// With packet loss, AOO's resend must recover almost everything; the rest becomes brief gaps.
void lossyNetwork (double lossRate)
{
    const int port = 47140;
    networkAudio::Receiver rx;
    networkAudio::Sender tx;
    LossyRelay relay (port + 1, port, lossRate);
    check (rx.start (port, channels, rate, block, 0.2), "lossy: receiver starts");
    check (tx.start ("127.0.0.1", port + 1, channels, rate, block, 4000), "lossy: sender starts");

    std::vector<std::vector<float>> in (channels, std::vector<float> (block)), out (channels, std::vector<float> (block));
    std::vector<const float*> inPtrs; std::vector<float*> outPtrs;
    for (int c = 0; c < channels; ++c)
    {
        std::fill (in[c].begin(), in[c].end(), channelValue (c));
        inPtrs.push_back (in[c].data()); outPtrs.push_back (out[c].data());
    }
    const int blocks = int (8.0 * rate / block);
    auto next = std::chrono::steady_clock::now();
    long bad = 0, measured = 0;
    for (int b = 0; b < blocks; ++b)
    {
        tx.process (inPtrs.data(), channels, block);
        const bool got = rx.process (outPtrs.data(), channels, block);
        if (b > blocks / 4)
            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < block; ++i, ++measured)
                    if (! got || std::abs (out[c][i] - channelValue (c)) > 0.01f)
                        ++bad;
        next += std::chrono::microseconds (long (block / rate * 1e6));
        std::this_thread::sleep_until (next);
    }
    const double badFraction = measured ? double (bad) / double (measured) : 1.0;
    std::printf ("loss %.0f%%: dropped %ld of %ld packets, %.3f%% bad samples\n", lossRate * 100.0,
                 relay.dropped.load(), relay.dropped.load() + relay.forwarded.load(), badFraction * 100.0);
    check (relay.dropped > 0, "relay actually dropped packets");
    check (badFraction < 0.02, "less than 2% of samples lost at this loss rate (resend recovers)");
    tx.stop();
    rx.stop();
}

void silenceWithoutSender()
{
    networkAudio::Receiver rx;
    check (rx.start (47112, channels, rate, block, 0.05), "idle receiver starts");
    std::vector<std::vector<float>> out (channels, std::vector<float> (block, 1.0f));
    std::vector<float*> ptrs;
    for (auto& v : out) ptrs.push_back (v.data());
    check (! rx.process (ptrs.data(), channels, block), "no audio reported without sender");
    bool silent = true;
    for (auto& v : out) for (float s : v) silent = silent && s == 0.0f;
    check (silent, "output is silent without sender");
    rx.stop();
    check (! rx.process (ptrs.data(), channels, block), "stopped receiver outputs silence");
}

void portInUse()
{
    networkAudio::Receiver a, b;
    check (a.start (47113, channels, rate, block, 0.05), "first receiver binds");
    check (! b.start (47113, channels, rate, block, 0.05), "second receiver on same port fails cleanly");
}
}

int main()
{
    silenceWithoutSender();
    portInUse();
    loopback (47110, 6.0, 0.05);
    loopback (47111, 6.0, 0.15);
    lossyNetwork (0.02);
    std::printf (failures == 0 ? "NetworkAudioTests passed\n" : "NetworkAudioTests FAILED\n");
    return failures == 0 ? 0 : 1;
}
