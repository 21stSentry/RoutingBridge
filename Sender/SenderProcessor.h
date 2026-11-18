#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "../Source/NetworkAudio.h"

// RoutingBridge Sender: a pass-through effect (VST3 or standalone) that streams its
// 12 input channels (7.1.4 or 12 discrete) over UDP to RoutingBridge's Network input.
class SenderProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int channels = 12;
    static constexpr int streamBlock = 256; // fixed AOO block; host blocks of any size are re-blocked

    SenderProcessor()
        : AudioProcessor (BusesProperties()
                              .withInput ("Input", juce::AudioChannelSet::create7point1point4(), true)
                              .withOutput ("Output", juce::AudioChannelSet::create7point1point4(), true))
    {
        for (auto& v : staging)
            v.assign (streamBlock, 0.0f);
    }

    ~SenderProcessor() override { sender.stop(); }

    const juce::String getName() const override { return "RoutingBridge Sender"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override
    {
        const auto in = layouts.getMainInputChannelSet();
        return in == layouts.getMainOutputChannelSet()
            && (in == juce::AudioChannelSet::create7point1point4() || in == juce::AudioChannelSet::discreteChannels (channels));
    }

    void prepareToPlay (double sampleRate, int) override
    {
        currentRate = sampleRate;
        stagedFrames = 0;
        if (wantStreaming.load())
            startStreaming();
    }

    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        const int numChannels = std::min (buffer.getNumChannels(), channels);
        const int frames = buffer.getNumSamples();
        if (! streaming.load (std::memory_order_acquire))
            return; // pass-through untouched

        std::array<const float*, channels> inputs {};
        int done = 0;
        while (done < frames)
        {
            const int n = std::min (frames - done, streamBlock - stagedFrames);
            for (int ch = 0; ch < channels; ++ch)
            {
                float* dest = staging[(size_t) ch].data() + stagedFrames;
                if (ch < numChannels)
                    std::copy_n (buffer.getReadPointer (ch) + done, n, dest);
                else
                    std::fill_n (dest, n, 0.0f);
            }
            stagedFrames += n;
            done += n;
            if (stagedFrames == streamBlock)
            {
                for (size_t ch = 0; ch < inputs.size(); ++ch)
                    inputs[ch] = staging[ch].data();
                sender.process (inputs.data(), channels, streamBlock);
                stagedFrames = 0;
            }
        }
    }

    // Message thread only.
    juce::String startStreaming()
    {
        stopStreaming();
        wantStreaming.store (true);
        if (! sender.start (host, port, channels, currentRate, streamBlock, packetSize))
        {
            wantStreaming.store (false);
            return "Could not start streaming to " + host + ":" + juce::String (port);
        }
        stagedFrames = 0;
        streaming.store (true, std::memory_order_release);
        return {};
    }

    void stopStreaming()
    {
        wantStreaming.store (false);
        streaming.store (false, std::memory_order_release);
        sender.stop();
    }

    bool isStreaming() const { return streaming.load(); }
    uint64_t packetsSent() const { return sender.stats.packetsOut.load(); }

    void setDestination (const juce::String& newHost, int newPort)
    {
        host = newHost.trim();
        port = newPort;
    }

    juce::String getHost() const { return host; }
    int getPort() const { return port; }
    int getPacketSize() const { return packetSize; }

    void getStateInformation (juce::MemoryBlock& destData) override
    {
        juce::XmlElement xml ("RoutingBridgeSender");
        xml.setAttribute ("host", host);
        xml.setAttribute ("port", port);
        xml.setAttribute ("packetSize", packetSize);
        xml.setAttribute ("streaming", wantStreaming.load());
        copyXmlToBinary (xml, destData);
    }

    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size); xml != nullptr && xml->hasTagName ("RoutingBridgeSender"))
        {
            host = xml->getStringAttribute ("host", host);
            const int p = xml->getIntAttribute ("port", port);
            if (p >= 1024 && p <= 65535)
                port = p;
            const int ps = xml->getIntAttribute ("packetSize", packetSize);
            if (ps >= 256 && ps <= 4096)
                packetSize = ps;
            wantStreaming.store (xml->getBoolAttribute ("streaming", false));
            if (wantStreaming.load() && currentRate > 0.0)
                startStreaming();
        }
    }

private:
    networkAudio::Sender sender;
    std::array<std::vector<float>, channels> staging;
    int stagedFrames = 0;
    double currentRate = 0.0;
    juce::String host { "127.0.0.1" };
    int port = 47100;
    int packetSize = 1200;
    std::atomic<bool> wantStreaming { false };
    std::atomic<bool> streaming { false };
};

class SenderEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SenderEditor (SenderProcessor& p) : AudioProcessorEditor (p), processor (p)
    {
        hostEditor.setText (p.getHost(), false);
        hostEditor.setTextToShowWhenEmpty ("Mac address (e.g. 100.64.0.2)", juce::Colours::grey);
        portEditor.setText (juce::String (p.getPort()), false);
        portEditor.setInputRestrictions (5, "0123456789");
        hostLabel.setText ("Mac address", juce::dontSendNotification);
        portLabel.setText ("Port", juce::dontSendNotification);
        startButton.onClick = [this]
        {
            if (processor.isStreaming())
                processor.stopStreaming();
            else
            {
                const int port = portEditor.getText().getIntValue();
                if (hostEditor.getText().trim().isEmpty() || port < 1024 || port > 65535)
                    error = "Enter the Mac's address and a port from 1024 to 65535";
                else
                {
                    processor.setDestination (hostEditor.getText(), port);
                    error = processor.startStreaming();
                }
            }
            refresh();
        };
        for (auto* c : std::initializer_list<juce::Component*> { &hostLabel, &hostEditor, &portLabel, &portEditor, &startButton, &statusLabel })
            addAndMakeVisible (c);
        setSize (420, 150);
        refresh();
        startTimerHz (4);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (12);
        auto row1 = area.removeFromTop (28);
        hostLabel.setBounds (row1.removeFromLeft (90));
        hostEditor.setBounds (row1);
        area.removeFromTop (6);
        auto row2 = area.removeFromTop (28);
        portLabel.setBounds (row2.removeFromLeft (90));
        portEditor.setBounds (row2.removeFromLeft (80));
        row2.removeFromLeft (12);
        startButton.setBounds (row2);
        area.removeFromTop (6);
        statusLabel.setBounds (area);
    }

    void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff202428)); }

private:
    void timerCallback() override { refresh(); }

    void refresh()
    {
        startButton.setButtonText (processor.isStreaming() ? "Stop streaming" : "Start streaming");
        hostEditor.setEnabled (! processor.isStreaming());
        portEditor.setEnabled (! processor.isStreaming());
        statusLabel.setText (error.isNotEmpty() ? error
                                 : processor.isStreaming() ? "Streaming 12 channels, " + juce::String ((juce::int64) processor.packetsSent()) + " packets sent"
                                                           : "Idle. Put this on a 12-channel (7.1.4) bus.",
                             juce::dontSendNotification);
    }

    SenderProcessor& processor;
    juce::Label hostLabel, portLabel, statusLabel;
    juce::TextEditor hostEditor, portEditor;
    juce::TextButton startButton;
    juce::String error;
};

inline juce::AudioProcessorEditor* SenderProcessor::createEditor() { return new SenderEditor (*this); }
