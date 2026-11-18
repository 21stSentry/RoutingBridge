#include <juce_audio_utils/juce_audio_utils.h>
#include "NetworkAudio.h"
#include "SpatialMix.h"
#include "SpeakerSettings.h"
#include "StartupEnvelope.h"
#include <CoreAudio/CoreAudio.h>

namespace
{
constexpr int kBridgeChannels = 12;
constexpr int kInputScanChannels = 16;
constexpr int kOutputChannels = 16;
constexpr int kRingCapacityFrames = 1 << 18;
constexpr int kDefaultTargetLatencyMs = 100;

constexpr std::array<int, kBridgeChannels> kADMPlayerMotuOutputs {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12
};

constexpr std::array<const char*, kInputScanChannels> kSpeakerNames {
    "L", "R", "C", "LFE", "Ls", "Rs", "Lrs", "Rrs",
    "Ltf", "Rtf", "Ltr", "Rtr", "Tfc", "Tbc", "Lw", "Rw"
};

template <typename T>
T clampValue (T value, T low, T high)
{
    return std::max (low, std::min (value, high));
}

juce::BigInteger channelMask (int numChannels)
{
    juce::BigInteger mask;
    mask.setRange (0, numChannels, true);
    return mask;
}

struct MeterBank
{
    void clear()
    {
        for (auto& value : levels)
            value.store (0.0f, std::memory_order_relaxed);
    }

    void update (const float* const* data, int numChannels, int numSamples)
    {
        for (int ch = 0; ch < kBridgeChannels; ++ch)
        {
            float peak = 0.0f;

            if (ch < numChannels && data[ch] != nullptr)
            {
                const auto* samples = data[ch];
                for (int i = 0; i < numSamples; ++i)
                    peak = std::max (peak, std::abs (samples[i]));
            }

            const auto old = levels[(size_t) ch].load (std::memory_order_relaxed);
            levels[(size_t) ch].store (std::max (peak, old * 0.92f), std::memory_order_relaxed);
        }
    }

    std::array<std::atomic<float>, kBridgeChannels> levels {};
};

struct OutputMeterBank
{
    void clear()
    {
        for (auto& value : levels)
            value.store (0.0f, std::memory_order_relaxed);
    }

    void update (const float* const* data, int numChannels, int numSamples)
    {
        for (int ch = 0; ch < kOutputChannels; ++ch)
        {
            float peak = 0.0f;

            if (ch < numChannels && data[ch] != nullptr)
            {
                const auto* samples = data[ch];
                for (int i = 0; i < numSamples; ++i)
                    peak = std::max (peak, std::abs (samples[i]));
            }

            const auto old = levels[(size_t) ch].load (std::memory_order_relaxed);
            levels[(size_t) ch].store (std::max (peak, old * 0.92f), std::memory_order_relaxed);
        }
    }

    std::array<std::atomic<float>, kOutputChannels> levels {};
};

class AudioFifo
{
public:
    AudioFifo()
    {
        for (auto& channel : channels)
            channel.resize ((size_t) capacity, 0.0f);
    }

    void reset()
    {
        for (auto& channel : channels)
            std::fill (channel.begin(), channel.end(), 0.0f);

        writeFrame.store (0, std::memory_order_release);
        readFrame.store (0, std::memory_order_release);
        overrunCount.store (0, std::memory_order_relaxed);
        underrunCount.store (0, std::memory_order_relaxed);
    }

    void write (const float* const* input, int numInputChannels, int numSamples)
    {
        auto write = writeFrame.load (std::memory_order_relaxed);
        const auto read = readFrame.load (std::memory_order_acquire);
        const auto used = write - read;
        const auto freeFrames = capacity - 2 - (int) used;

        if (freeFrames <= 0)
        {
            overrunCount.fetch_add (1, std::memory_order_relaxed);
            return;
        }

        const auto framesToWrite = std::min (numSamples, freeFrames);
        if (framesToWrite < numSamples)
            overrunCount.fetch_add (1, std::memory_order_relaxed);

        for (int i = 0; i < framesToWrite; ++i)
        {
            const auto index = (int) ((write + i) & mask);

            for (int ch = 0; ch < kBridgeChannels; ++ch)
                channels[(size_t) ch][(size_t) index] = (ch < numInputChannels && input[ch] != nullptr) ? input[ch][i] : 0.0f;
        }

        writeFrame.store (write + framesToWrite, std::memory_order_release);
    }

    int readResampled (float* const* output,
                       int numOutputChannels,
                       int numSamples,
                       const std::array<std::atomic<int>, kOutputChannels>& mapping,
                       double nominalRatio,
                       int targetFillFrames,
                       double& fractionalReadFrame,
                       bool& primed)
    {
        auto write = writeFrame.load (std::memory_order_acquire);

        if (! primed)
        {
            if (write < targetFillFrames)
            {
                clearOutput (output, numOutputChannels, numSamples);
                underrunCount.fetch_add (1, std::memory_order_relaxed);
                return 0;
            }

            fractionalReadFrame = (double) (write - targetFillFrames);
            primed = true;
        }

        int framesRendered = 0;

        for (int i = 0; i < numSamples; ++i)
        {
            write = writeFrame.load (std::memory_order_acquire);
            const auto readBase = (int64_t) std::floor (fractionalReadFrame);
            const auto available = write - readBase;

            if (available < 2)
            {
                for (int outCh = 0; outCh < numOutputChannels; ++outCh)
                    if (output[outCh] != nullptr)
                        output[outCh][i] = 0.0f;

                primed = false;
                underrunCount.fetch_add (1, std::memory_order_relaxed);
                continue;
            }

            const auto fillError = (double) (available - targetFillFrames) / (double) std::max (targetFillFrames, 1);
            const auto correction = clampValue (fillError * 0.002, -0.01, 0.01);
            const auto ratio = clampValue (nominalRatio * (1.0 + correction), nominalRatio * 0.98, nominalRatio * 1.02);
            const auto frac = fractionalReadFrame - (double) readBase;
            const auto index0 = (int) (readBase & mask);
            const auto index1 = (int) ((readBase + 1) & mask);

            for (int outCh = 0; outCh < numOutputChannels; ++outCh)
            {
                if (output[outCh] == nullptr)
                    continue;

                const auto sourceCh = mapping[(size_t) outCh].load (std::memory_order_relaxed);

                if (sourceCh < 0 || sourceCh >= kBridgeChannels)
                {
                    output[outCh][i] = 0.0f;
                    continue;
                }

                const auto y0 = channels[(size_t) sourceCh][(size_t) index0];
                const auto y1 = channels[(size_t) sourceCh][(size_t) index1];
                output[outCh][i] = (float) (y0 + (y1 - y0) * frac);
            }

            fractionalReadFrame += ratio;
            readFrame.store ((int64_t) std::floor (fractionalReadFrame), std::memory_order_release);
            ++framesRendered;
        }

        return framesRendered;
    }

    int getFillFrames() const
    {
        return (int) (writeFrame.load (std::memory_order_acquire) - readFrame.load (std::memory_order_acquire));
    }

    int64_t getUnderruns() const { return underrunCount.load (std::memory_order_relaxed); }
    int64_t getOverruns() const { return overrunCount.load (std::memory_order_relaxed); }

private:
    void clearOutput (float* const* output, int numOutputChannels, int numSamples)
    {
        for (int ch = 0; ch < numOutputChannels; ++ch)
            if (output[ch] != nullptr)
                juce::FloatVectorOperations::clear (output[ch], numSamples);
    }

    static constexpr int capacity = kRingCapacityFrames;
    static constexpr int mask = capacity - 1;

    std::array<std::vector<float>, kBridgeChannels> channels;
    std::atomic<int64_t> writeFrame { 0 };
    std::atomic<int64_t> readFrame { 0 };
    std::atomic<int64_t> underrunCount { 0 };
    std::atomic<int64_t> overrunCount { 0 };
};

class BridgeEngine
{
public:
    BridgeEngine()
    {
        for (auto& gain : inputGains)
            gain.store (1.0f, std::memory_order_relaxed);

        juce::PropertiesFile::Options options;
        options.applicationName = "RoutingBridge";
        options.filenameSuffix = "settings";
        options.folderName = "RoutingBridge";
        options.osxLibrarySubFolder = "Application Support";
        preferences.setStorageParameters (options);
        phantomCenterEnabled.store (preferences.getUserSettings()->getBoolValue ("phantomCenter", true));

        headphoneFeedEnabled.store (preferences.getUserSettings()->getBoolValue ("headphoneFeed", true));
        auto savedSpeakers = preferences.getUserSettings()->getXmlValue ("speakerConfiguration");
        speakerSettings.restore (savedSpeakers.get());
        for (size_t index = 0; index < lrSumOutputs.size(); ++index)
            lrSumOutputs[index].store (speakerSettings.lrSumOutputs[index], std::memory_order_relaxed);
        for (size_t ch = 0; ch < mapping.size(); ++ch)
        {
            mapping[ch].store (speakerSettings.routes[ch], std::memory_order_relaxed);
            inputGains[ch].store (speakerSettings.speakers.gains[ch], std::memory_order_relaxed);
        }

        auto inputError = inputManager.initialise (0, 0, nullptr, false);
        juce::String outputError;
        ensureCoreAudioTypeSelected (inputManager);
        inputManager.addAudioCallback (&bridgeCallback);
        auto selectionError = selectDefaultDevicesIfPresent();

        if (selectionError.isNotEmpty())
            lastError = selectionError;
        else if (inputError.isNotEmpty())
            lastError = inputError;
        else if (outputError.isNotEmpty())
            lastError = outputError;
    }

    ~BridgeEngine()
    {
        stopNetworkInput();
        inputManager.removeAudioCallback (&bridgeCallback);
    }

    juce::StringArray getInputDevices()
    {
        return getDeviceNames (inputManager, true);
    }

    juce::String useAppAudioDevice()
    {
        const auto name = findDeviceContaining (inputManager, true, "RoutingBridge Audio");
        if (name.isEmpty())
            return "Install RoutingBridge Audio and restart your Mac first";
        if (! isOutputOpen() || getOutputDeviceName() == name)
            return "Select the MOTU hardware output before using the app audio device";
        if (const auto error = setInputDevice (name); error.isNotEmpty())
            return error;

        // Only this explicit user action changes the Mac's default playback device.
        CFStringRef uid = CFSTR ("com.routingbridge.audio.device");
        AudioObjectID device = kAudioObjectUnknown;
        UInt32 size = sizeof (device);
        AudioObjectPropertyAddress address { kAudioHardwarePropertyTranslateUIDToDevice,
                                            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        auto status = AudioObjectGetPropertyData (kAudioObjectSystemObject, &address,
                                                  sizeof (uid), &uid, &size, &device);
        if (status != noErr || device == kAudioObjectUnknown)
            return "RoutingBridge Audio could not be located by Core Audio";
        address.mSelector = kAudioHardwarePropertyDefaultOutputDevice;
        status = AudioObjectSetPropertyData (kAudioObjectSystemObject, &address, 0, nullptr, sizeof (device), &device);
        return status == noErr ? juce::String() : "Could not select the Mac playback output (Core Audio " + juce::String (status) + ")";
    }

    juce::StringArray getOutputDevices()
    {
        auto names = getDeviceNames (inputManager, false);
        names.removeString ("RoutingBridge Audio"); // Feeding the loopback into itself causes feedback.
        return names;
    }

    juce::String getInputDeviceName() const { return inputManager.getAudioDeviceSetup().inputDeviceName; }
    juce::String getOutputDeviceName() const { return inputManager.getAudioDeviceSetup().outputDeviceName; }

    juce::Array<double> getSampleRates() const
    {
        if (getInputDeviceName() == "RoutingBridge Audio")
            return { 48000.0 };
        if (auto* device = inputManager.getCurrentAudioDevice())
            return device->getAvailableSampleRates();

        return { 44100.0, 48000.0, 88200.0, 96000.0 };
    }

    juce::Array<int> getBufferSizes() const
    {
        if (auto* device = inputManager.getCurrentAudioDevice())
            return device->getAvailableBufferSizes();

        return { 64, 128, 256, 512, 1024 };
    }

    double getSampleRate() const
    {
        if (auto* device = inputManager.getCurrentAudioDevice())
            return device->getCurrentSampleRate();

        return 48000.0;
    }

    int getBufferSize() const
    {
        if (auto* device = inputManager.getCurrentAudioDevice())
            return device->getCurrentBufferSizeSamples();

        return 256;
    }

    juce::String setInputDevice (const juce::String& deviceName)
    {
        auto setup = inputManager.getAudioDeviceSetup();
        setup.inputDeviceName = deviceName;
        setup.inputChannels = channelMask (kInputScanChannels);
        setup.outputChannels = channelMask (kOutputChannels);
        setup.useDefaultInputChannels = false;
        setup.useDefaultOutputChannels = false;
        setup.sampleRate = deviceName == "RoutingBridge Audio" ? 48000.0 : getSampleRate();
        setup.bufferSize = getBufferSize();
        resetTransport();
        const auto error = inputManager.setAudioDeviceSetup (setup, true);
        if (error.isEmpty())
        {
            preferences.getUserSettings()->setValue ("inputDevice", deviceName);
            preferences.getUserSettings()->saveIfNeeded();
        }
        return error;
    }

    juce::String setOutputDevice (const juce::String& deviceName)
    {
        if (deviceName == "RoutingBridge Audio")
            return "Select a hardware output; RoutingBridge Audio cannot feed itself";
        auto setup = inputManager.getAudioDeviceSetup();
        setup.outputDeviceName = deviceName;
        setup.inputChannels = channelMask (kInputScanChannels);
        setup.outputChannels = channelMask (kOutputChannels);
        setup.useDefaultInputChannels = false;
        setup.useDefaultOutputChannels = false;
        resetTransport();
        // Pause the auxiliary feed during the change, then follow the actual selected device.
        motuOutputSelected.store (false, std::memory_order_relaxed);
        const auto error = inputManager.setAudioDeviceSetup (setup, true);
        motuOutputSelected.store (getOutputDeviceName().containsIgnoreCase ("1248"), std::memory_order_relaxed);
        return error;
    }

    juce::String setSampleRate (double sampleRate)
    {
        if (getInputDeviceName() == "RoutingBridge Audio" && sampleRate != 48000.0)
            return "RoutingBridge Audio operates at 48 kHz";
        auto inputSetup = inputManager.getAudioDeviceSetup();
        inputSetup.sampleRate = sampleRate;
        inputSetup.inputChannels = channelMask (kInputScanChannels);
        inputSetup.outputChannels = channelMask (kOutputChannels);
        inputSetup.useDefaultInputChannels = false;
        inputSetup.useDefaultOutputChannels = false;
        const auto error = inputManager.setAudioDeviceSetup (inputSetup, true);

        resetTransport();
        return error;
    }

    juce::String setBufferSize (int bufferSize)
    {
        auto inputSetup = inputManager.getAudioDeviceSetup();
        inputSetup.bufferSize = bufferSize;
        inputSetup.inputChannels = channelMask (kInputScanChannels);
        inputSetup.outputChannels = channelMask (kOutputChannels);
        inputSetup.useDefaultInputChannels = false;
        inputSetup.useDefaultOutputChannels = false;
        const auto error = inputManager.setAudioDeviceSetup (inputSetup, true);

        resetTransport();
        return error;
    }

    juce::String setMapping (int outputChannel, int inputChannel)
    {
        if (juce::isPositiveAndBelow (outputChannel, kOutputChannels))
        {
            mapping[(size_t) outputChannel].store (inputChannel, std::memory_order_relaxed);
            return saveSpeakerSettings();
        }
        return {};
    }

    void applySpeakerOutputs (const std::array<int, kInputScanChannels>& inputToOutput)
    {
        for (auto& output : mapping)
            output.store (-1, std::memory_order_relaxed);

        for (int inputCh = 0; inputCh < kBridgeChannels; ++inputCh)
        {
            const auto outputCh = inputToOutput[(size_t) inputCh] - 1;

            if (juce::isPositiveAndBelow (outputCh, kOutputChannels))
                mapping[(size_t) outputCh].store (inputCh, std::memory_order_relaxed);
        }
    }

    juce::String applySpeakerConfig (const SpeakerConfigState& config)
    {
        speakerSettings.speakers = config;
        applySpeakerOutputs (config.outputs);

        for (int ch = 0; ch < kInputScanChannels; ++ch)
            inputGains[(size_t) ch].store (config.gains[(size_t) ch], std::memory_order_relaxed);
        return saveSpeakerSettings();
    }

    SpeakerConfigState getSpeakerConfig() const
    {
        auto config = speakerSettings.speakers;
        const auto outputs = getSpeakerOutputs();
        for (size_t ch = 0; ch < kBridgeChannels; ++ch)
            config.outputs[ch] = outputs[ch];
        return config;
    }

    std::array<int, kInputScanChannels> getSpeakerOutputs() const
    {
        std::array<int, kInputScanChannels> inputToOutput {};

        for (int out = 0; out < kOutputChannels; ++out)
        {
            const auto input = getMapping (out);

            if (juce::isPositiveAndBelow (input, kInputScanChannels))
                inputToOutput[(size_t) input] = out + 1;
        }

        return inputToOutput;
    }

    int getMapping (int outputChannel) const
    {
        return juce::isPositiveAndBelow (outputChannel, kOutputChannels)
                   ? mapping[(size_t) outputChannel].load (std::memory_order_relaxed)
                   : -1;
    }

    float getInputLevel (int channel) const { return inputMeters.levels[(size_t) channel].load (std::memory_order_relaxed); }
    float getOutputLevel (int channel) const { return outputMeters.levels[(size_t) channel].load (std::memory_order_relaxed); }
    int getFillFrames() const { return fifo.getFillFrames(); }
    int64_t getUnderruns() const { return fifo.getUnderruns(); }
    int64_t getOverruns() const { return fifo.getOverruns(); }
    int64_t getInputCallbackCount() const { return inputCallbackCount.load (std::memory_order_relaxed); }
    int64_t getOutputCallbackCount() const { return outputCallbackCount.load (std::memory_order_relaxed); }
    int getLastInputChannelCount() const { return lastInputChannelCount.load (std::memory_order_relaxed); }
    int getLastOutputChannelCount() const { return lastOutputChannelCount.load (std::memory_order_relaxed); }
    float getLastInputPeak() const { return lastInputPeak.load (std::memory_order_relaxed); }
    juce::String getLastError() const { return lastError; }
    void setTestToneEnabled (bool enabled) { testToneEnabled.store (enabled, std::memory_order_relaxed); }
    bool isPhantomCenterEnabled() const { return phantomCenterEnabled.load (std::memory_order_relaxed); }
    void setPhantomCenterEnabled (bool enabled)
    {
        phantomCenterEnabled.store (enabled, std::memory_order_relaxed);
        preferences.getUserSettings()->setValue ("phantomCenter", enabled);
        preferences.getUserSettings()->saveIfNeeded();
    }
    // Network input: receives up to 12 channels of PCM audio over UDP (sent by the
    // RoutingBridge sender) and uses them instead of the selected input device.
    bool isNetworkInputActive() const { return networkActive.load (std::memory_order_relaxed); }
    int getNetworkPort() { return preferences.getUserSettings()->getIntValue ("networkPort", 47100); }
    int getNetworkLatencyMs() { return preferences.getUserSettings()->getIntValue ("networkLatencyMs", 100); }
    uint64_t getNetworkPacketsIn() const { return networkReceiver.stats.packetsIn.load (std::memory_order_relaxed); }
    uint64_t getNetworkUnderruns() const { return networkReceiver.stats.underruns.load (std::memory_order_relaxed); }

    juce::String startNetworkInput (int port, int latencyMs)
    {
        if (! juce::isPositiveAndBelow (port, 65536) || port < 1024)
            return "Network port must be between 1024 and 65535";
        const auto block = getBufferSize();
        if (block <= 0 || block > (int) networkAudio::Receiver::maxFrames)
            return "Open an audio device before starting network input";
        stopNetworkInput();
        if (! networkReceiver.start (port, kBridgeChannels, getSampleRate(), block, latencyMs / 1000.0))
            return "Could not listen on UDP port " + juce::String (port) + " (already in use?)";
        networkBlock.store (block, std::memory_order_relaxed);
        networkRate.store (getSampleRate(), std::memory_order_relaxed);
        networkActive.store (true, std::memory_order_release);
        preferences.getUserSettings()->setValue ("networkPort", port);
        preferences.getUserSettings()->setValue ("networkLatencyMs", latencyMs);
        preferences.getUserSettings()->saveIfNeeded();
        return {};
    }

    void stopNetworkInput()
    {
        networkActive.store (false, std::memory_order_release);
        networkReceiver.stop();
    }

    // Call from the UI timer: restarts the receiver if the device rate or block size changed.
    void maintainNetworkInput()
    {
        if (isNetworkInputActive()
            && (getBufferSize() != networkBlock.load (std::memory_order_relaxed)
                || std::abs (getSampleRate() - networkRate.load (std::memory_order_relaxed)) > 0.5))
            lastError = startNetworkInput (getNetworkPort(), getNetworkLatencyMs());
    }

    bool isHeadphoneFeedEnabled() const { return headphoneFeedEnabled.load (std::memory_order_relaxed); }
    void setHeadphoneFeedEnabled (bool enabled)
    {
        headphoneFeedEnabled.store (enabled, std::memory_order_relaxed);
        preferences.getUserSettings()->setValue ("headphoneFeed", enabled);
        preferences.getUserSettings()->saveIfNeeded();
    }
    bool isHeadphoneFeedActive() const
    {
        return headphoneFeedEnabled.load (std::memory_order_relaxed)
            && motuOutputSelected.load (std::memory_order_relaxed);
    }
    bool isLRSumEnabled (int output) const
    {
        return output >= 3 && output <= 4 && lrSumOutputs[(size_t) (output - 3)].load (std::memory_order_relaxed);
    }
    juce::String setLRSumEnabled (int output, bool enabled)
    {
        if (output < 3 || output > 4)
            return {};
        lrSumOutputs[(size_t) (output - 3)].store (enabled, std::memory_order_relaxed);
        speakerSettings.lrSumOutputs[(size_t) (output - 3)] = enabled;
        return saveSpeakerSettings();
    }
    bool isTestToneEnabled() const { return testToneEnabled.load (std::memory_order_relaxed); }

    bool isInputOpen() const
    {
        return inputManager.getCurrentAudioDevice() != nullptr && getInputDeviceName().isNotEmpty();
    }
    bool isOutputOpen() const
    {
        const auto setup = inputManager.getAudioDeviceSetup();
        return inputManager.getCurrentAudioDevice() != nullptr && setup.outputDeviceName.isNotEmpty();
    }

private:
    juce::String saveSpeakerSettings()
    {
        for (size_t ch = 0; ch < mapping.size(); ++ch)
            speakerSettings.routes[ch] = getMapping ((int) ch);
        const auto xml = speakerSettings.toXml();
        preferences.getUserSettings()->setValue ("speakerConfiguration", &xml);
        return preferences.getUserSettings()->saveIfNeeded() ? juce::String()
                                                            : "Could not save speaker configuration";
    }

    juce::String selectDefaultDevicesIfPresent()
    {
        juce::String error;

        const auto savedInput = preferences.getUserSettings()->getValue ("inputDevice");
        juce::String selectedInput;
        if (getInputDevices().contains (savedInput))
            selectedInput = savedInput;
        else
            for (const auto* hint : { "RoutingBridge Audio", "BlackHole 16ch", "BlackHole 64ch", "Dolby Audio Bridge", "Dante" })
                if (const auto device = findDeviceContaining (inputManager, true, hint); device.isNotEmpty())
                {
                    selectedInput = device;
                    break;
                }

        const auto output = findDeviceContaining (inputManager, false, "1248");
        auto setup = inputManager.getAudioDeviceSetup();
        setup.inputDeviceName = selectedInput;
        setup.outputDeviceName = output;
        setup.inputChannels = selectedInput.isNotEmpty() ? channelMask (kInputScanChannels) : juce::BigInteger();
        setup.outputChannels = output.isNotEmpty() ? channelMask (kOutputChannels) : juce::BigInteger();
        setup.useDefaultInputChannels = false;
        setup.useDefaultOutputChannels = false;
        setup.sampleRate = 48000.0;
        setup.bufferSize = 256;
        error = inputManager.setAudioDeviceSetup (setup, false);
        motuOutputSelected.store (error.isEmpty() && output.isNotEmpty());
        if (error.isEmpty() && selectedInput.isNotEmpty())
        {
            preferences.getUserSettings()->setValue ("inputDevice", selectedInput);
            preferences.getUserSettings()->saveIfNeeded();
        }
        if (error.isEmpty() && selectedInput.isEmpty())
            error = "Install the app audio device, or select another multichannel input";
        if (output.isEmpty())
            error += (error.isEmpty() ? "" : "; ") + juce::String ("No MOTU 1248 output device was found");

        return error;
    }

    class BridgeCallback final : public juce::AudioIODeviceCallback
    {
    public:
        explicit BridgeCallback (BridgeEngine& ownerIn) : owner (ownerIn) {}

        void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                               int numInputChannels,
                                               float* const* outputChannelData,
                                               int numOutputChannels,
                                               int numSamples,
                                               const juce::AudioIODeviceCallbackContext&) override
        {
            if (numSamples > (int) networkAudio::Receiver::maxFrames)
            {
                for (int ch = 0; ch < numOutputChannels; ++ch)
                    if (outputChannelData[ch] != nullptr)
                        juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);
                return;
            }
            for (int ch = 0; ch < numOutputChannels; ++ch)
                if (outputChannelData[ch] != nullptr)
                    juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);

            if (owner.networkActive.load (std::memory_order_acquire))
            {
                // Network audio replaces the device input. A mismatched block (device
                // is changing) yields silence until the receiver is restarted.
                const bool matches = numSamples == owner.networkBlock.load (std::memory_order_relaxed);
                for (size_t ch = 0; ch < owner.networkPtrs.size(); ++ch)
                    owner.networkPtrs[ch] = owner.networkBuffers[ch].data();
                if (matches)
                    owner.networkReceiver.process (owner.networkPtrs.data(), kBridgeChannels, numSamples);
                else
                    for (auto* p : owner.networkPtrs)
                        juce::FloatVectorOperations::clear (p, std::min (numSamples, (int) networkAudio::Receiver::maxFrames));
                inputChannelData = owner.networkConstPtrs.data();
                numInputChannels = kBridgeChannels;
            }

            owner.inputCallbackCount.fetch_add (1, std::memory_order_relaxed);
            owner.outputCallbackCount.fetch_add (1, std::memory_order_relaxed);
            owner.lastInputChannelCount.store (numInputChannels, std::memory_order_relaxed);
            owner.lastOutputChannelCount.store (numOutputChannels, std::memory_order_relaxed);
            owner.lastInputPeak.store (getPeak (inputChannelData, numInputChannels, numSamples), std::memory_order_relaxed);
            owner.inputMeters.update (inputChannelData, numInputChannels, numSamples);

            const auto bridgedChannels = std::min (numOutputChannels, kOutputChannels);

            if (owner.testToneEnabled.load (std::memory_order_relaxed))
                renderTestTone (outputChannelData, bridgedChannels, numSamples);
            else
            {
                std::array<int, spatialMix::outputCount> routes;
                std::array<float, spatialMix::inputCount> gains;
                for (size_t ch = 0; ch < routes.size(); ++ch)
                    routes[ch] = owner.mapping[ch].load (std::memory_order_relaxed);
                for (size_t ch = 0; ch < gains.size(); ++ch)
                    gains[ch] = owner.inputGains[ch].load (std::memory_order_relaxed);
                spatialMix::render (inputChannelData, numInputChannels, outputChannelData, bridgedChannels,
                                    numSamples, routes, gains, owner.isPhantomCenterEnabled(),
                                    owner.isHeadphoneFeedActive(), owner.isLRSumEnabled (3), owner.isLRSumEnabled (4));
            }

            startupEnvelope.process (outputChannelData, numOutputChannels, numSamples);
            owner.outputMeters.update (const_cast<const float* const*> (outputChannelData),
                                       bridgedChannels,
                                       numSamples);
        }

        void audioDeviceAboutToStart (juce::AudioIODevice* device) override
        {
            startupEnvelope.reset (device != nullptr ? device->getCurrentSampleRate() : 48000.0);
            testTonePhase = 0.0;
            if (device != nullptr)
            {
                owner.inputSampleRate.store (device->getCurrentSampleRate(), std::memory_order_relaxed);
                owner.outputSampleRate.store (device->getCurrentSampleRate(), std::memory_order_relaxed);
            }
        }

        void audioDeviceStopped() override {}

    private:
        static float getPeak (const float* const* inputChannelData, int numInputChannels, int numSamples)
        {
            float peak = 0.0f;

            for (int ch = 0; ch < numInputChannels; ++ch)
            {
                if (inputChannelData[ch] == nullptr)
                    continue;

                for (int i = 0; i < numSamples; ++i)
                    peak = std::max (peak, std::abs (inputChannelData[ch][i]));
            }

            return peak;
        }

        void renderTestTone (float* const* outputChannelData, int numOutputChannels, int numSamples)
        {
            const auto sampleRate = owner.outputSampleRate.load (std::memory_order_relaxed);
            const auto phaseDelta = sampleRate > 0.0 ? juce::MathConstants<double>::twoPi * 440.0 / sampleRate : 0.0;

            for (int i = 0; i < numSamples; ++i)
            {
                const auto sample = (float) (std::sin (testTonePhase) * 0.08);
                testTonePhase += phaseDelta;

                if (testTonePhase >= juce::MathConstants<double>::twoPi)
                    testTonePhase -= juce::MathConstants<double>::twoPi;

                for (int ch = 0; ch < numOutputChannels; ++ch)
                    if (outputChannelData[ch] != nullptr)
                        outputChannelData[ch][i] = sample;
            }
        }

        BridgeEngine& owner;
        StartupEnvelope startupEnvelope;
        double testTonePhase = 0.0;
    };

    class OutputCallback final : public juce::AudioIODeviceCallback
    {
    public:
        explicit OutputCallback (BridgeEngine& ownerIn) : owner (ownerIn) {}

        void audioDeviceIOCallbackWithContext (const float* const*,
                                               int,
                                               float* const* outputChannelData,
                                               int numOutputChannels,
                                               int numSamples,
                                               const juce::AudioIODeviceCallbackContext&) override
        {
            owner.outputCallbackCount.fetch_add (1, std::memory_order_relaxed);
            owner.lastOutputChannelCount.store (numOutputChannels, std::memory_order_relaxed);
            const auto inputRate = owner.inputSampleRate.load (std::memory_order_relaxed);
            const auto outputRate = owner.outputSampleRate.load (std::memory_order_relaxed);
            const auto bridgedChannels = std::min (numOutputChannels, kOutputChannels);

            if (owner.testToneEnabled.load (std::memory_order_relaxed))
            {
                renderTestTone (outputChannelData, bridgedChannels, numSamples, outputRate);
            }
            else
            {
                const auto nominalRatio = inputRate > 0.0 && outputRate > 0.0 ? inputRate / outputRate : 1.0;
                const auto targetFill = (int) std::round (outputRate * kDefaultTargetLatencyMs / 1000.0);

                owner.fifo.readResampled (outputChannelData,
                                          bridgedChannels,
                                          numSamples,
                                          owner.mapping,
                                          nominalRatio,
                                          targetFill,
                                          fractionalReadFrame,
                                          primed);
            }

            owner.outputMeters.update (const_cast<const float* const*> (outputChannelData),
                                       bridgedChannels,
                                       numSamples);
        }

        void audioDeviceAboutToStart (juce::AudioIODevice* device) override
        {
            if (device != nullptr)
                owner.outputSampleRate.store (device->getCurrentSampleRate(), std::memory_order_relaxed);

            primed = false;
            fractionalReadFrame = 0.0;
        }

        void audioDeviceStopped() override
        {
            primed = false;
        }

    private:
        void renderTestTone (float* const* outputChannelData, int numOutputChannels, int numSamples, double sampleRate)
        {
            const auto phaseDelta = sampleRate > 0.0 ? juce::MathConstants<double>::twoPi * 440.0 / sampleRate : 0.0;

            for (int i = 0; i < numSamples; ++i)
            {
                const auto sample = (float) (std::sin (testTonePhase) * 0.08);
                testTonePhase += phaseDelta;

                if (testTonePhase >= juce::MathConstants<double>::twoPi)
                    testTonePhase -= juce::MathConstants<double>::twoPi;

                for (int ch = 0; ch < numOutputChannels; ++ch)
                    if (outputChannelData[ch] != nullptr)
                        outputChannelData[ch][i] = sample;
            }
        }

        BridgeEngine& owner;
        double fractionalReadFrame = 0.0;
        double testTonePhase = 0.0;
        bool primed = false;
    };

    static juce::StringArray getDeviceNames (juce::AudioDeviceManager& manager, bool inputs)
    {
        juce::StringArray names;

        if (auto* type = manager.getCurrentDeviceTypeObject())
        {
            type->scanForDevices();
            names = type->getDeviceNames (inputs);
        }

        return names;
    }

    static juce::String findDeviceContaining (juce::AudioDeviceManager& manager, bool inputs, const juce::String& text)
    {
        for (const auto& name : getDeviceNames (manager, inputs))
            if (name.containsIgnoreCase (text))
                return name;

        return {};
    }

    static void ensureCoreAudioTypeSelected (juce::AudioDeviceManager& manager)
    {
        if (manager.getCurrentDeviceTypeObject() != nullptr)
            return;

        const auto& types = manager.getAvailableDeviceTypes();

        for (auto* type : types)
        {
            if (type != nullptr && type->getTypeName().containsIgnoreCase ("core"))
            {
                manager.setCurrentAudioDeviceType (type->getTypeName(), false);
                return;
            }
        }

        if (! types.isEmpty() && types[0] != nullptr)
            manager.setCurrentAudioDeviceType (types[0]->getTypeName(), false);
    }

    void closeInputDevice()
    {
        auto setup = inputManager.getAudioDeviceSetup();
        setup.inputDeviceName = {};
        setup.outputDeviceName = {};
        setup.inputChannels.clear();
        setup.outputChannels.clear();
        setup.useDefaultInputChannels = false;
        setup.useDefaultOutputChannels = false;
        inputManager.setAudioDeviceSetup (setup, false);
    }

    void closeOutputDevice()
    {
        auto setup = inputManager.getAudioDeviceSetup();
        setup.outputDeviceName = {};
        setup.outputChannels.clear();
        setup.useDefaultOutputChannels = false;
        inputManager.setAudioDeviceSetup (setup, false);
    }

    void resetTransport()
    {
        fifo.reset();
        inputMeters.clear();
        outputMeters.clear();
        inputCallbackCount.store (0, std::memory_order_relaxed);
        outputCallbackCount.store (0, std::memory_order_relaxed);
        lastInputChannelCount.store (0, std::memory_order_relaxed);
        lastOutputChannelCount.store (0, std::memory_order_relaxed);
        lastInputPeak.store (0.0f, std::memory_order_relaxed);
    }

    SpeakerSettings speakerSettings;
    juce::ApplicationProperties preferences;
    juce::AudioDeviceManager inputManager;
    AudioFifo fifo;
    MeterBank inputMeters;
    OutputMeterBank outputMeters;
    std::array<std::atomic<int>, kOutputChannels> mapping;
    std::atomic<double> inputSampleRate { 48000.0 };
    std::atomic<double> outputSampleRate { 48000.0 };
    std::atomic<int64_t> inputCallbackCount { 0 };
    std::atomic<int64_t> outputCallbackCount { 0 };
    std::atomic<int> lastInputChannelCount { 0 };
    std::atomic<int> lastOutputChannelCount { 0 };
    std::atomic<float> lastInputPeak { 0.0f };
    networkAudio::Receiver networkReceiver;
    std::atomic<bool> networkActive { false };
    std::atomic<int> networkBlock { 0 };
    std::atomic<double> networkRate { 0.0 };
    std::array<std::vector<float>, kBridgeChannels> networkBuffers = makeNetworkBuffers();
    std::array<float*, kBridgeChannels> networkPtrs {};
    std::array<const float*, kBridgeChannels> networkConstPtrs = makeConstPtrs (networkBuffers);
    static std::array<std::vector<float>, kBridgeChannels> makeNetworkBuffers()
    {
        std::array<std::vector<float>, kBridgeChannels> b;
        for (auto& v : b)
            v.assign (networkAudio::Receiver::maxFrames, 0.0f);
        return b;
    }
    static std::array<const float*, kBridgeChannels> makeConstPtrs (std::array<std::vector<float>, kBridgeChannels>& b)
    {
        std::array<const float*, kBridgeChannels> p {};
        for (size_t i = 0; i < p.size(); ++i)
            p[i] = b[i].data();
        return p;
    }
    std::atomic<bool> testToneEnabled { false };
    std::atomic<bool> headphoneFeedEnabled { true };
    std::array<std::atomic<bool>, 2> lrSumOutputs {};
    std::atomic<bool> phantomCenterEnabled { true };
    std::atomic<bool> motuOutputSelected { false };
    std::array<std::atomic<float>, kInputScanChannels> inputGains {};
    juce::String lastError;
    BridgeCallback bridgeCallback { *this };
};

class LevelMeter final : public juce::Component
{
public:
    void setChannelNumber (int newChannelNumber)
    {
        channelNumber = newChannelNumber;
        repaint();
    }

    void setLevel (float newLevel)
    {
        level = clampValue (newLevel, 0.0f, 1.0f);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillRoundedRectangle (bounds, 2.0f);

        auto fill = bounds;
        fill.removeFromTop (bounds.getHeight() * (1.0f - level));
        g.setColour (level > 0.8f ? juce::Colours::orange : juce::Colours::limegreen);
        g.fillRoundedRectangle (fill, 2.0f);

        const auto numberText = juce::String (channelNumber);
        const auto numberArea = getLocalBounds().removeFromBottom (30);
        const auto fontHeight = channelNumber >= 10 ? 12.0f : 15.0f;
        g.setColour (juce::Colours::white.withAlpha (0.92f));
        g.setFont (juce::FontOptions (fontHeight, juce::Font::bold));
        g.drawText (numberText,
                    numberArea,
                    juce::Justification::centred,
                    false);
    }

private:
    float level = 0.0f;
    int channelNumber = 0;
};

class SpeakerConfigComponent final : public juce::Component
{
public:
    explicit SpeakerConfigComponent (const SpeakerConfigState& config)
    {

        for (int ch = 0; ch < kInputScanChannels; ++ch)
        {
            nameLabels[(size_t) ch].setText (juce::String (kSpeakerNames[(size_t) ch]) + "  Ch " + juce::String (ch + 1),
                                             juce::dontSendNotification);
            nameLabels[(size_t) ch].setColour (juce::Label::textColourId, juce::Colours::white);
            nameLabels[(size_t) ch].setJustificationType (juce::Justification::centredLeft);
            addAndMakeVisible (nameLabels[(size_t) ch]);

            auto& outputBox = outputBoxes[(size_t) ch];
            outputBox.addItem ("None", 1);
            for (int out = 1; out <= kOutputChannels; ++out)
                outputBox.addItem (juce::String (out), out + 1);
            outputBox.setSelectedId (config.outputs[(size_t) ch] + 1, juce::dontSendNotification);
            addAndMakeVisible (outputBox);

            auto& trim = trimEditors[(size_t) ch];
            trim.setInputRestrictions (8, "-.0123456789");
            trim.setText (juce::String (20.0 * std::log10 (config.gains[(size_t) ch]), 3), juce::dontSendNotification);
            trim.setJustification (juce::Justification::centred);
            addAndMakeVisible (trim);

            auto& delay = delayEditors[(size_t) ch];
            delay.setInputRestrictions (6, "0123456789");
            delay.setText (juce::String (config.delaysMs[(size_t) ch]), juce::dontSendNotification);
            delay.setTooltip ("Saved with the configuration; delay processing is not implemented yet.");
            delay.setJustification (juce::Justification::centred);
            addAndMakeVisible (delay);
        }

        header.setText ("Channel          Output        Trim dB       Delay ms (inactive)", juce::dontSendNotification);
        header.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (header);

        resetButton.setButtonText ("Reset");
        resetButton.onClick = [this] { resetToADMPlayerMap(); };
        addAndMakeVisible (resetButton);

        applyButton.setButtonText ("Apply");
        applyButton.onClick = [this]
        {
            if (onApply != nullptr)
                onApply (getConfig());
        };
        addAndMakeVisible (applyButton);

        closeButton.setButtonText ("Close");
        closeButton.onClick = [this]
        {
            if (onClose != nullptr)
                onClose();
        };
        addAndMakeVisible (closeButton);

        setSize (620, 720);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff2a2a2a));
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (20);
        header.setBounds (area.removeFromTop (28));

        auto rows = area.removeFromTop (kInputScanChannels * 34);
        for (int ch = 0; ch < kInputScanChannels; ++ch)
        {
            auto row = rows.removeFromTop (34).reduced (0, 3);
            nameLabels[(size_t) ch].setBounds (row.removeFromLeft (150));
            outputBoxes[(size_t) ch].setBounds (row.removeFromLeft (120).reduced (4, 0));
            trimEditors[(size_t) ch].setBounds (row.removeFromLeft (100).reduced (4, 0));
            delayEditors[(size_t) ch].setBounds (row.removeFromLeft (100).reduced (4, 0));
        }

        auto buttons = area.removeFromBottom (42);
        closeButton.setBounds (buttons.removeFromRight (110).reduced (4));
        applyButton.setBounds (buttons.removeFromRight (110).reduced (4));
        resetButton.setBounds (buttons.removeFromRight (110).reduced (4));
    }

    std::function<void (SpeakerConfigState)> onApply;
    std::function<void()> onClose;

private:
    SpeakerConfigState getConfig() const
    {
        SpeakerConfigState config;

        for (int ch = 0; ch < kInputScanChannels; ++ch)
        {
            config.outputs[(size_t) ch] = outputBoxes[(size_t) ch].getSelectedId() - 1;
            const auto trimDb = clampValue (trimEditors[(size_t) ch].getText().getDoubleValue(), -60.0, 20.0);
            config.gains[(size_t) ch] = (float) std::pow (10.0, trimDb / 20.0);
            config.delaysMs[(size_t) ch] = clampValue (delayEditors[(size_t) ch].getText().getIntValue(), 0, 999999);
        }

        return config;
    }

    void resetToADMPlayerMap()
    {
        for (int ch = 0; ch < kInputScanChannels; ++ch)
        {
            const auto output = ch < kBridgeChannels ? kADMPlayerMotuOutputs[(size_t) ch] : 0;
            outputBoxes[(size_t) ch].setSelectedId (output + 1, juce::dontSendNotification);
            trimEditors[(size_t) ch].setText ("0.0", juce::dontSendNotification);
            delayEditors[(size_t) ch].setText ("0", juce::dontSendNotification);
        }
    }

    juce::Label header;
    std::array<juce::Label, kInputScanChannels> nameLabels;
    std::array<juce::ComboBox, kInputScanChannels> outputBoxes;
    std::array<juce::TextEditor, kInputScanChannels> trimEditors;
    std::array<juce::TextEditor, kInputScanChannels> delayEditors;
    juce::TextButton resetButton;
    juce::TextButton applyButton;
    juce::TextButton closeButton;
};

class MainComponent final : public juce::Component,
                            private juce::ComboBox::Listener,
                            private juce::Timer
{
public:
    MainComponent()
    {
        addLabeledCombo ("Audio input", inputDeviceBox);
        addLabeledCombo ("MOTU output", outputDeviceBox);
        addLabeledCombo ("Sample rate", sampleRateBox);
        addLabeledCombo ("Buffer", bufferSizeBox);

        testToneButton.setButtonText ("MOTU test");
        testToneButton.onClick = [this]
        {
            engine.setTestToneEnabled (testToneButton.getToggleState());
        };
        addAndMakeVisible (testToneButton);

        headphoneFeedButton.setButtonText ("L/R sum to Headphone 2 (15/16)");
        headphoneFeedButton.setToggleState (engine.isHeadphoneFeedEnabled(), juce::dontSendNotification);
        headphoneFeedButton.onClick = [this]
        {
            engine.setHeadphoneFeedEnabled (headphoneFeedButton.getToggleState());
            refreshMatrix();
        };
        addAndMakeVisible (headphoneFeedButton);

        for (size_t index = 0; index < lrSumButtons.size(); ++index)
        {
            const int output = (int) index + 3;
            auto& button = lrSumButtons[index];
            button.setButtonText ("L/R sum to " + juce::String (output));
            button.setToggleState (engine.isLRSumEnabled (output), juce::dontSendNotification);
            button.setTooltip ("Replace output " + juce::String (output)
                + " with (L + R) / 2 after trims and phantom-center processing. Turn off to restore its matrix route.");
            button.onClick = [this, index, output]
            {
                lastError = engine.setLRSumEnabled (output, lrSumButtons[index].getToggleState());
                refreshMatrix();
            };
            addAndMakeVisible (button);
        }

        phantomCenterButton.setButtonText ("Phantom center (-3 dB; 6 dB headroom)");
        phantomCenterButton.setToggleState (engine.isPhantomCenterEnabled(), juce::dontSendNotification);
        phantomCenterButton.onClick = [this]
        {
            engine.setPhantomCenterEnabled (phantomCenterButton.getToggleState());
            refreshMatrix();
        };
        addAndMakeVisible (phantomCenterButton);

        installAudioButton.setButtonText ("Install audio device...");
        installAudioButton.setTooltip ("Install RoutingBridge Audio. Requires macOS administrator authentication and a restart.");
        installAudioButton.onClick = [this]
        {
            const auto package = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
                .getChildFile ("Contents/Resources/RoutingBridgeAudio.pkg");
            if (! package.existsAsFile() || ! package.startAsProcess())
                lastError = "Could not open the bundled RoutingBridge Audio installer";
        };
        addAndMakeVisible (installAudioButton);

        useAudioButton.setButtonText ("Use app audio device");
        useAudioButton.setTooltip ("Select RoutingBridge Audio as input and as the Mac playback output. Select MOTU output first.");
        useAudioButton.onClick = [this]
        {
            lastError = engine.useAppAudioDevice();
            refreshDevices();
            refreshRatesAndBuffers();
            refreshMatrix();
        };
        addAndMakeVisible (useAudioButton);

        networkInputButton.setButtonText ("Network input");
        networkInputButton.setTooltip ("Receive up to 12 channels over UDP from the RoutingBridge sender instead of the audio input.");
        networkInputButton.onClick = [this]
        {
            if (networkInputButton.getToggleState())
            {
                lastError = engine.startNetworkInput (networkPortEditor.getText().getIntValue(),
                                                      networkLatencyBox.getSelectedId());
                if (lastError.isNotEmpty())
                    networkInputButton.setToggleState (false, juce::dontSendNotification);
            }
            else
                engine.stopNetworkInput();
        };
        addAndMakeVisible (networkInputButton);
        networkPortEditor.setText (juce::String (engine.getNetworkPort()), false);
        networkPortEditor.setInputRestrictions (5, "0123456789");
        networkPortEditor.setTooltip ("UDP port to listen on (1024-65535)");
        addAndMakeVisible (networkPortEditor);
        for (int ms : { 50, 100, 200, 500, 1000 })
            networkLatencyBox.addItem (juce::String (ms) + " ms", ms);
        networkLatencyBox.setSelectedId (engine.getNetworkLatencyMs(), juce::dontSendNotification);
        if (networkLatencyBox.getSelectedId() == 0)
            networkLatencyBox.setSelectedId (100, juce::dontSendNotification);
        networkLatencyBox.setTooltip ("Network jitter buffer: more latency survives a worse connection");
        addAndMakeVisible (networkLatencyBox);

        audioSetupButton.setButtonText ("Audio MIDI Setup");
        audioSetupButton.onClick = []
        {
            juce::File ("/System/Applications/Utilities/Audio MIDI Setup.app").startAsProcess();
        };
        addAndMakeVisible (audioSetupButton);

        speakerConfigButton.setButtonText ("Speaker config");
        speakerConfigButton.onClick = [this] { showSpeakerConfig(); };
        addAndMakeVisible (speakerConfigButton);

        statusLabel.setJustificationType (juce::Justification::centredLeft);
        statusLabel.setColour (juce::Label::textColourId, juce::Colours::white);
        addAndMakeVisible (statusLabel);

        for (int ch = 0; ch < kBridgeChannels; ++ch)
        {
            inputLabels[(size_t) ch].setText (juce::String (ch + 1) + " " + kSpeakerNames[(size_t) ch], juce::dontSendNotification);
            inputMeterLabels[(size_t) ch].setText (juce::String (ch + 1), juce::dontSendNotification);
            inputLabels[(size_t) ch].setJustificationType (juce::Justification::centred);
            inputMeterLabels[(size_t) ch].setJustificationType (juce::Justification::centred);
            addAndMakeVisible (inputLabels[(size_t) ch]);
            addAndMakeVisible (inputMeterLabels[(size_t) ch]);
            inputMeters[(size_t) ch].setChannelNumber (ch + 1);
            addAndMakeVisible (inputMeters[(size_t) ch]);

            for (int out = 0; out < kOutputChannels; ++out)
            {
                auto& button = matrix[(size_t) out][(size_t) ch];
                button.setClickingTogglesState (true);
                button.setRadioGroupId (1000 + out, juce::dontSendNotification);
                button.onClick = [this, out, ch]
                {
                    lastError = engine.setMapping (out, ch);
                    refreshMatrix();
                };
                addAndMakeVisible (button);
            }
        }

        for (int ch = 0; ch < kOutputChannels; ++ch)
        {
            outputLabels[(size_t) ch].setText ("Out " + juce::String (ch + 1), juce::dontSendNotification);
            outputMeterLabels[(size_t) ch].setText (juce::String (ch + 1), juce::dontSendNotification);
            outputLabels[(size_t) ch].setJustificationType (juce::Justification::centred);
            outputMeterLabels[(size_t) ch].setJustificationType (juce::Justification::centred);
            outputMeters[(size_t) ch].setChannelNumber (ch + 1);
            addAndMakeVisible (outputLabels[(size_t) ch]);
            addAndMakeVisible (outputMeterLabels[(size_t) ch]);
            addAndMakeVisible (outputMeters[(size_t) ch]);
        }

        refreshDevices();
        refreshRatesAndBuffers();
        refreshMatrix();
        lastError = engine.getLastError();
        startTimerHz (20);
        setSize (1240, 896);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (16);
        auto top = area.removeFromTop (222);
        auto row1 = top.removeFromTop (36);
        inputDeviceBox.setBounds (row1.removeFromLeft (330).reduced (4));
        outputDeviceBox.setBounds (row1.removeFromLeft (330).reduced (4));
        sampleRateBox.setBounds (row1.removeFromLeft (150).reduced (4));
        bufferSizeBox.setBounds (row1.removeFromLeft (130).reduced (4));
        auto actions = top.removeFromTop (36);
        testToneButton.setBounds (actions.removeFromLeft (150).reduced (8, 4));
        speakerConfigButton.setBounds (actions.removeFromLeft (170).reduced (8, 4));
        headphoneFeedButton.setBounds (actions.removeFromLeft (340).reduced (8, 4));
        phantomCenterButton.setBounds (actions.removeFromLeft (440).reduced (8, 4));
        auto sumActions = top.removeFromTop (36);
        for (auto& button : lrSumButtons)
            button.setBounds (sumActions.removeFromLeft (180).reduced (8, 4));
        auto deviceActions = top.removeFromTop (36);
        installAudioButton.setBounds (deviceActions.removeFromLeft (210).reduced (4));
        useAudioButton.setBounds (deviceActions.removeFromLeft (230).reduced (4));
        audioSetupButton.setBounds (deviceActions.removeFromLeft (190).reduced (4));
        auto networkRow = top.removeFromTop (36);
        networkInputButton.setBounds (networkRow.removeFromLeft (150).reduced (8, 4));
        networkPortEditor.setBounds (networkRow.removeFromLeft (80).reduced (4));
        networkLatencyBox.setBounds (networkRow.removeFromLeft (110).reduced (4));
        statusLabel.setBounds (top.removeFromTop (42).reduced (4));

        auto meterArea = area.removeFromLeft (360);
        auto inputArea = meterArea.removeFromTop (310);
        auto outputArea = meterArea.removeFromTop (310);
        layoutMeters (inputArea, inputMeterLabels, inputMeters);
        layoutOutputMeters (outputArea, outputMeterLabels, outputMeters);

        auto matrixArea = area.reduced (12, 0);
        const auto labelW = 62;
        const auto labelH = 24;
        const auto cell = std::min ((matrixArea.getWidth() - labelW) / kBridgeChannels,
                                    (matrixArea.getHeight() - labelH) / kOutputChannels);
        matrixArea = matrixArea.withSizeKeepingCentre (labelW + cell * kBridgeChannels, labelH + cell * kOutputChannels);

        for (int in = 0; in < kBridgeChannels; ++in)
            inputLabels[(size_t) in].setBounds (matrixArea.getX() + labelW + in * cell, matrixArea.getY(), cell, labelH);

        for (int out = 0; out < kOutputChannels; ++out)
        {
            outputLabels[(size_t) out].setBounds (matrixArea.getX(), matrixArea.getY() + labelH + out * cell, labelW, cell);

            for (int in = 0; in < kBridgeChannels; ++in)
                matrix[(size_t) out][(size_t) in].setBounds (matrixArea.getX() + labelW + in * cell + 3,
                                                             matrixArea.getY() + labelH + out * cell + 3,
                                                             cell - 6,
                                                             cell - 6);
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff20242a));
        g.setColour (juce::Colours::white.withAlpha (0.82f));
        g.setFont (15.0f);
        g.drawText ("Channel mapping matrix", getLocalBounds().reduced (16).removeFromBottom (24), juce::Justification::right);
    }

private:
    void addLabeledCombo (const juce::String& label, juce::ComboBox& box)
    {
        box.setTextWhenNothingSelected (label);
        box.addListener (this);
        addAndMakeVisible (box);
    }

    void refreshDevices()
    {
        fillCombo (inputDeviceBox, engine.getInputDevices(), engine.getInputDeviceName());
        fillCombo (outputDeviceBox, engine.getOutputDevices(), engine.getOutputDeviceName());
    }

    void refreshRatesAndBuffers()
    {
        sampleRateBox.clear (juce::dontSendNotification);
        for (auto rate : engine.getSampleRates())
            sampleRateBox.addItem (juce::String ((int) rate), (int) rate);
        sampleRateBox.setSelectedId ((int) engine.getSampleRate(), juce::dontSendNotification);

        bufferSizeBox.clear (juce::dontSendNotification);
        for (auto size : engine.getBufferSizes())
            bufferSizeBox.addItem (juce::String (size), size);
        bufferSizeBox.setSelectedId (engine.getBufferSize(), juce::dontSendNotification);
    }

    static void fillCombo (juce::ComboBox& box, const juce::StringArray& names, const juce::String& selected)
    {
        box.clear (juce::dontSendNotification);
        int id = 1;
        int selectedId = 0;

        for (const auto& name : names)
        {
            box.addItem (name, id);
            if (name == selected)
                selectedId = id;
            ++id;
        }

        box.setSelectedId (selectedId, juce::dontSendNotification);
    }

    void comboBoxChanged (juce::ComboBox* box) override
    {
        juce::String error;

        if (box == &inputDeviceBox)
            error = engine.setInputDevice (inputDeviceBox.getText());
        else if (box == &outputDeviceBox)
            error = engine.setOutputDevice (outputDeviceBox.getText());
        else if (box == &sampleRateBox)
            error = engine.setSampleRate ((double) sampleRateBox.getSelectedId());
        else if (box == &bufferSizeBox)
            error = engine.setBufferSize (bufferSizeBox.getSelectedId());

        if (error.isNotEmpty())
        {
            lastError = error;
            statusLabel.setText (lastError, juce::dontSendNotification);
        }
        else
        {
            lastError.clear();
        }

        refreshRatesAndBuffers();
        refreshMatrix();
    }

    void refreshMatrix()
    {
        for (int out = 0; out < kOutputChannels; ++out)
            for (int in = 0; in < kBridgeChannels; ++in)
            {
                auto& button = matrix[(size_t) out][(size_t) in];
                const bool speakerSum = engine.isLRSumEnabled (out + 1);
                const bool reserved = speakerSum || (out >= 14 && engine.isHeadphoneFeedActive());
                button.setEnabled (! reserved);
                button.setToggleState (! reserved && engine.getMapping (out) == in, juce::dontSendNotification);
                button.setTooltip (speakerSum ? "Reserved for L/R sum to " + juce::String (out + 1)
                    : reserved ? "Reserved for L/R sum to Headphone 2"
                    : engine.isPhantomCenterEnabled() && in == 2 ? "Center is folded into L/R; this source is silent"
                    : engine.isPhantomCenterEnabled() && in < 2 ? "Front includes center at -3 dB; mix has 6 dB headroom" : "");
            }
    }

    void showSpeakerConfig()
    {
        auto* content = new SpeakerConfigComponent (engine.getSpeakerConfig());
        content->onApply = [this] (SpeakerConfigState config)
        {
            lastError = engine.applySpeakerConfig (config);
            refreshMatrix();
        };
        content->onClose = [content]
        {
            if (auto* window = content->findParentComponentOfClass<juce::DialogWindow>())
                window->exitModalState (0);
        };

        juce::DialogWindow::LaunchOptions options;
        options.content.setOwned (content);
        options.dialogTitle = "Speaker Configuration";
        options.dialogBackgroundColour = juce::Colour (0xff2a2a2a);
        options.escapeKeyTriggersCloseButton = true;
        options.useNativeTitleBar = true;
        options.resizable = false;
        options.launchAsync();
    }

    void timerCallback() override
    {
        engine.maintainNetworkInput();
        for (int ch = 0; ch < kBridgeChannels; ++ch)
        {
            inputMeters[(size_t) ch].setLevel (engine.getInputLevel (ch));
        }

        for (int ch = 0; ch < kOutputChannels; ++ch)
        {
            outputMeters[(size_t) ch].setLevel (engine.getOutputLevel (ch));
        }

        auto status = "Input: " + juce::String (engine.isInputOpen() ? "open" : "closed")
                    + " peak " + juce::String (engine.getLastInputPeak(), 4)
                    + "    Output: " + juce::String (engine.isOutputOpen() ? "open" : "closed")
                    + "    Phantom: " + juce::String (engine.isPhantomCenterEnabled() ? "on (-6 dB)" : "off")
                    + "    HP2 sum: " + juce::String (engine.isHeadphoneFeedActive() ? "on (15/16)" : "off")
                    + "    MOTU test: " + juce::String (engine.isTestToneEnabled() ? "on" : "off")
                    + (engine.isNetworkInputActive()
                           ? "    Network: " + juce::String ((juce::int64) engine.getNetworkPacketsIn()) + " pkts, "
                                 + juce::String ((juce::int64) engine.getNetworkUnderruns()) + " dropouts"
                           : juce::String());

        if (lastError.isNotEmpty())
            status = "Error: " + lastError + "    " + status;

        statusLabel.setText (status, juce::dontSendNotification);
    }

    static void layoutMeters (juce::Rectangle<int> area,
                              std::array<juce::Label, kBridgeChannels>& labels,
                              std::array<LevelMeter, kBridgeChannels>& meters)
    {
        const auto meterW = area.getWidth() / kBridgeChannels;
        auto labelRow = area.removeFromTop (28);

        for (int ch = 0; ch < kBridgeChannels; ++ch)
        {
            labels[(size_t) ch].setBounds (labelRow.removeFromLeft (meterW));
            meters[(size_t) ch].setBounds (area.getX() + ch * meterW + 4, area.getY(), meterW - 8, area.getHeight());
        }
    }

    static void layoutOutputMeters (juce::Rectangle<int> area,
                                    std::array<juce::Label, kOutputChannels>& labels,
                                    std::array<LevelMeter, kOutputChannels>& meters)
    {
        const auto meterW = area.getWidth() / kOutputChannels;
        auto labelRow = area.removeFromTop (28);

        for (int ch = 0; ch < kOutputChannels; ++ch)
        {
            labels[(size_t) ch].setBounds (labelRow.removeFromLeft (meterW));
            meters[(size_t) ch].setBounds (area.getX() + ch * meterW + 3, area.getY(), meterW - 6, area.getHeight());
        }
    }

    juce::TooltipWindow tooltips { this, 500 };
    BridgeEngine engine;
    juce::ComboBox inputDeviceBox;
    juce::ComboBox outputDeviceBox;
    juce::ComboBox sampleRateBox;
    juce::ComboBox bufferSizeBox;
    juce::ToggleButton testToneButton;
    juce::ToggleButton headphoneFeedButton;
    std::array<juce::ToggleButton, 2> lrSumButtons;
    juce::ToggleButton phantomCenterButton;
    juce::ToggleButton networkInputButton;
    juce::TextEditor networkPortEditor;
    juce::ComboBox networkLatencyBox;
    juce::TextButton speakerConfigButton;
    juce::TextButton installAudioButton;
    juce::TextButton useAudioButton;
    juce::TextButton audioSetupButton;
    juce::Label statusLabel;
    juce::String lastError;
    std::array<juce::Label, kBridgeChannels> inputLabels;
    std::array<juce::Label, kOutputChannels> outputLabels;
    std::array<juce::Label, kBridgeChannels> inputMeterLabels;
    std::array<juce::Label, kOutputChannels> outputMeterLabels;
    std::array<LevelMeter, kBridgeChannels> inputMeters;
    std::array<LevelMeter, kOutputChannels> outputMeters;
    std::array<std::array<juce::ToggleButton, kBridgeChannels>, kOutputChannels> matrix;
};

class RoutingBridgeApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        mainWindow = std::make_unique<MainWindow> (getApplicationName());
    }

    void shutdown() override
    {
        mainWindow = nullptr;
    }

    void systemRequestedQuit() override
    {
        quit();
    }

private:
    class MainWindow final : public juce::DocumentWindow
    {
    public:
        explicit MainWindow (juce::String name)
            : DocumentWindow (std::move (name),
                              juce::Desktop::getInstance().getDefaultLookAndFeel().findColour (ResizableWindow::backgroundColourId),
                              DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainComponent(), true);
            centreWithSize (getWidth(), getHeight());
            setResizable (true, true);
            setVisible (true);
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }
    };

    std::unique_ptr<MainWindow> mainWindow;
};
}

START_JUCE_APPLICATION (RoutingBridgeApplication)
