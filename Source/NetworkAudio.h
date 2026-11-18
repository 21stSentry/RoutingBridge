#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <memory>
#include <vector>

#include "aoo.h"
#include "aoo_sink.h"
#include "aoo_source.h"
#include "codec/aoo_pcm.h"

// Point-to-point uncompressed (32-bit float PCM) audio over UDP, built on AOO.
// AOO supplies the jitter buffer, clock-drift resampling and packet resend.
// A Receiver feeds the audio callback; a Sender is fed from an audio callback.
// Audio-thread entry points never allocate, lock or touch the socket.
#if JUCE_WINDOWS
 #include <winsock2.h>
 #include <ws2tcpip.h>
 using SocketHandle = SOCKET;
#else
 #include <sys/socket.h>
 using SocketHandle = int;
#endif

namespace networkAudio
{
inline void initialise()
{
    static const bool done = (aoo_initialize (nullptr) == kAooOk);
    juce::ignoreUnused (done);
}

struct Stats
{
    std::atomic<uint64_t> packetsIn { 0 };
    std::atomic<uint64_t> packetsOut { 0 };
    std::atomic<uint64_t> underruns { 0 };
    std::atomic<uint64_t> pumpLoops { 0 };
};

// Shared UDP pump: reads packets with a short timeout, hands them to AOO,
// then lets AOO send whatever it has queued (data, pings, resend requests).
class Pump : public juce::Thread
{
public:
    explicit Pump (const juce::String& name) : juce::Thread (name) {}
    ~Pump() override { stopThread (2000); }

    Stats stats;

protected:
    virtual void handlePacket (const AooByte* data, int size, const void* addr, AooAddrSize len) = 0;
    virtual void sendPending() = 0;

    bool openSocket (int localPort)
    {
        socket = std::make_unique<juce::DatagramSocket> (false);
        if (! socket->bindToPort (localPort))
        {
            socket.reset();
            return false;
        }
        return true;
    }

    void closeSocket() { socket.reset(); }

    static AooInt32 AOO_CALL sendCallback (void* user, const AooByte* data, AooInt32 size,
                                           const void* address, AooAddrSize addrlen, AooFlag)
    {
        auto& self = *static_cast<Pump*> (user);
        // Send straight to the sockaddr AOO holds: JUCE's host/port write() does a
        // hostname lookup on every packet, far too slow at thousands of packets/s.
        const auto written = (int) ::sendto ((SocketHandle) self.socket->getRawSocketHandle(),
                                             reinterpret_cast<const char*> (data), (size_t) size, 0,
                                             static_cast<const sockaddr*> (address), (socklen_t) addrlen);
        if (written > 0)
            self.stats.packetsOut.fetch_add (1, std::memory_order_relaxed);
        return written;
    }

    void run() override
    {
        std::vector<AooByte> buffer (4096);
        while (! threadShouldExit())
        {
            if (socket->waitUntilReady (true, 2) > 0)
            {
                for (int burst = 0; burst < 64; ++burst)
                {
                    juce::String senderIp;
                    int senderPort = 0;
                    const int n = socket->read (buffer.data(), (int) buffer.size(), false, senderIp, senderPort);
                    if (n <= 0)
                        break;
                    AooSockAddrStorage storage {};
                    AooAddrSize len = sizeof (storage);
                    if (aoo_ipEndpointToSockAddr (senderIp.toRawUTF8(), (AooUInt16) senderPort,
                                                  kAooSocketIPv4, &storage, &len) == kAooOk)
                    {
                        stats.packetsIn.fetch_add (1, std::memory_order_relaxed);
                        handlePacket (buffer.data(), n, &storage, len);
                    }
                    if (socket->waitUntilReady (true, 0) <= 0)
                        break;
                }
            }
            sendPending();
            stats.pumpLoops.fetch_add (1, std::memory_order_relaxed);
        }
    }

    std::unique_ptr<juce::DatagramSocket> socket;
};

struct Guard
{
    explicit Guard (std::atomic<int>& c) : counter (c) { counter.fetch_add (1, std::memory_order_acq_rel); }
    ~Guard() { counter.fetch_sub (1, std::memory_order_acq_rel); }
    std::atomic<int>& counter;
};

class Receiver final : public Pump
{
public:
    Receiver() : Pump ("RoutingBridge network receiver") { initialise(); }
    ~Receiver() override { stop(); }

    // latencySeconds is the jitter-buffer target: larger survives worse networks.
    bool start (int listenPort, int numChannels, double sampleRate, int maxBlock, double latencySeconds)
    {
        stop();
        sink.reset (AooSink_new (0));
        if (sink == nullptr)
            return false;
        channels = numChannels;
        if (AooSink_setup (sink.get(), numChannels, sampleRate, maxBlock, kAooFixedBlockSize) != kAooOk
            || AooSink_setLatency (sink.get(), latencySeconds) != kAooOk
            || ! openSocket (listenPort))
        {
            sink.reset();
            return false;
        }
        running.store (true, std::memory_order_release);
        startThread();
        return true;
    }

    void stop()
    {
        running.store (false, std::memory_order_release);
        while (inProcess.load (std::memory_order_acquire) != 0)
            juce::Thread::sleep (1);
        stopThread (2000);
        closeSocket();
        sink.reset();
    }

    // Audio thread. Fills outputs with received audio, or silence if nothing is
    // arriving. Returns true when real audio was written.
    bool process (float* const* outputs, int numOutputs, int frames)
    {
        const Guard guard (inProcess);
        if (! running.load (std::memory_order_acquire) || sink == nullptr || frames > (int) maxFrames)
        {
            clear (outputs, numOutputs, frames);
            return false;
        }
        AooSample* ptrs[maxChannels] {};
        for (int ch = 0; ch < channels && ch < maxChannels; ++ch)
            ptrs[ch] = ch < numOutputs && outputs[ch] != nullptr ? outputs[ch] : scratch (ch);
        const auto state = AooSink_process (sink.get(), ptrs, frames, aoo_getCurrentNtpTime(), nullptr, nullptr);
        if (state != kAooOk)
        {
            clear (outputs, numOutputs, frames);
            stats.underruns.fetch_add (1, std::memory_order_relaxed);
            return false;
        }
        return true;
    }

    static constexpr int maxChannels = 32;
    static constexpr size_t maxFrames = 4096;

private:
    static void clear (float* const* outputs, int numOutputs, int frames)
    {
        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                std::fill (outputs[ch], outputs[ch] + frames, 0.0f);
    }

    float* scratch (int ch) { return junk.data() + static_cast<size_t> (ch) * maxFrames; }

    void handlePacket (const AooByte* data, int size, const void* addr, AooAddrSize len) override
    {
        AooSink_handleMessage (sink.get(), data, size, addr, len);
    }

    void sendPending() override { AooSink_send (sink.get(), &Pump::sendCallback, static_cast<Pump*> (this)); }

    struct SinkDeleter { void operator() (AooSink* s) const { AooSink_free (s); } };
    std::unique_ptr<AooSink, SinkDeleter> sink;
    std::atomic<bool> running { false };
    int channels = 0;
    std::vector<float> junk = std::vector<float> (static_cast<size_t> (maxChannels) * maxFrames);
    std::atomic<int> inProcess { 0 };
};

class Sender final : public Pump
{
public:
    Sender() : Pump ("RoutingBridge network sender") { initialise(); }
    ~Sender() override { stop(); }

    // packetSize is the UDP payload cap: 1200 is safe across the internet (below MTU);
    // larger values only suit loopback or LAN.
    bool start (const juce::String& remoteHost, int remotePort, int numChannels, double sampleRate, int maxBlock,
                int packetSize = 1200)
    {
        stop();
        source.reset (AooSource_new (0));
        if (source == nullptr)
            return false;
        channels = numChannels;

        AooFormatPcm fmt;
        AooFormatPcm_init (&fmt, numChannels, (AooInt32) sampleRate, maxBlock, kAooPcmFloat32);
        if (AooSource_setup (source.get(), numChannels, sampleRate, maxBlock, kAooFixedBlockSize) != kAooOk
            || AooSource_setFormat (source.get(), &fmt.header) != kAooOk
            || AooSource_setPacketSize (source.get(), packetSize) != kAooOk)
        {
            source.reset();
            return false;
        }

        AooSockAddrStorage storage {};
        AooAddrSize len = sizeof (storage);
        if (aoo_ipEndpointToSockAddr (remoteHost.toRawUTF8(), (AooUInt16) remotePort,
                                      kAooSocketIPv4, &storage, &len) != kAooOk)
        {
            source.reset();
            return false;
        }
        AooEndpoint sink { &storage, len, 0 };
        if (AooSource_addSink (source.get(), &sink, true) != kAooOk || ! openSocket (0))
        {
            source.reset();
            return false;
        }
        AooSource_startStream (source.get(), 0, nullptr);
        running.store (true, std::memory_order_release);
        startThread();
        return true;
    }

    void stop()
    {
        running.store (false, std::memory_order_release);
        while (inProcess.load (std::memory_order_acquire) != 0)
            juce::Thread::sleep (1);
        stopThread (2000);
        closeSocket();
        source.reset();
    }

    // Audio thread: queue this block for sending.
    void process (const float* const* inputs, int numInputs, int frames)
    {
        const Guard guard (inProcess);
        if (! running.load (std::memory_order_acquire) || source == nullptr || frames > (int) Receiver::maxFrames)
            return;
        AooSample* ptrs[Receiver::maxChannels] {};
        for (int ch = 0; ch < channels && ch < Receiver::maxChannels; ++ch)
            ptrs[ch] = const_cast<float*> (ch < numInputs && inputs[ch] != nullptr ? inputs[ch] : silence.data());
        AooSource_process (source.get(), ptrs, frames, aoo_getCurrentNtpTime());
    }

private:
    void handlePacket (const AooByte* data, int size, const void* addr, AooAddrSize len) override
    {
        AooSource_handleMessage (source.get(), data, size, addr, len);
    }

    void sendPending() override { AooSource_send (source.get(), &Pump::sendCallback, static_cast<Pump*> (this)); }

    struct SourceDeleter { void operator() (AooSource* s) const { AooSource_free (s); } };
    std::unique_ptr<AooSource, SourceDeleter> source;
    std::atomic<bool> running { false };
    int channels = 0;
    std::vector<float> silence = std::vector<float> (Receiver::maxFrames, 0.0f);
    std::atomic<int> inProcess { 0 };
};
}
