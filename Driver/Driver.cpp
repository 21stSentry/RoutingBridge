#include "Driver.h"
#include "LoopbackBuffer.h"

namespace
{
class LoopbackHandler final : public aspl::ControlRequestHandler, public aspl::IORequestHandler
{
public:
    OSStatus OnStartIO() override
    {
        buffer.reset();
        return kAudioHardwareNoError;
    }

    void OnWriteMixedOutput (const std::shared_ptr<aspl::Stream>&, Float64, Float64 timestamp,
                             const void* bytes, UInt32 bytesCount) override
    {
        buffer.write (timestamp, static_cast<const float*> (bytes),
                      bytesCount / (sizeof (float) * routingbridge::channels));
    }

    void OnReadClientInput (const std::shared_ptr<aspl::Client>&, const std::shared_ptr<aspl::Stream>&,
                            Float64, Float64 timestamp, void* bytes, UInt32 bytesCount) override
    {
        buffer.read (timestamp, static_cast<float*> (bytes),
                     bytesCount / (sizeof (float) * routingbridge::channels));
    }

private:
    routingbridge::LoopbackBuffer buffer;
};
}

std::shared_ptr<aspl::Driver> createRoutingBridgeDriver()
{
    auto tracer = std::make_shared<aspl::Tracer> (aspl::Tracer::Mode::Noop);
    auto context = std::make_shared<aspl::Context> (tracer);
    aspl::DeviceParameters parameters;
    parameters.Name = "RoutingBridge Audio";
    parameters.Manufacturer = "RoutingBridge";
    parameters.DeviceUID = "com.routingbridge.audio.device";
    parameters.ModelUID = "com.routingbridge.audio.model";
    parameters.ConfigurationApplicationBundleID = "com.routingbridge.app";
    parameters.SampleRate = routingbridge::sampleRate;
    parameters.ChannelCount = routingbridge::channels;
    parameters.ZeroTimeStampPeriod = 512;
    parameters.CanBeDefaultForSystemSounds = false;
    auto device = std::make_shared<aspl::Device> (context, parameters);

    // The stream has 16 channels; the preferred speaker layout uses the first 12.
    // This is the same order as kAudioChannelLayoutTag_Atmos_7_1_4.
    const AudioChannelLabel labels[] {
        kAudioChannelLabel_Left, kAudioChannelLabel_Right, kAudioChannelLabel_Center,
        kAudioChannelLabel_LFEScreen, kAudioChannelLabel_LeftSurround, kAudioChannelLabel_RightSurround,
        kAudioChannelLabel_RearSurroundLeft, kAudioChannelLabel_RearSurroundRight,
        kAudioChannelLabel_LeftTopFront, kAudioChannelLabel_RightTopFront,
        kAudioChannelLabel_LeftTopRear, kAudioChannelLabel_RightTopRear
    };
    std::vector<AudioChannelDescription> descriptions (12);
    for (size_t ch = 0; ch < descriptions.size(); ++ch)
        descriptions[ch].mChannelLabel = labels[ch];
    device->SetPreferredChannelsAsync (std::move (descriptions));

    aspl::StreamParameters stream;
    stream.Format = {};
    stream.Format.mSampleRate = routingbridge::sampleRate;
    stream.Format.mFormatID = kAudioFormatLinearPCM;
    stream.Format.mFormatFlags = static_cast<UInt32> (kAudioFormatFlagIsFloat)
                              | static_cast<UInt32> (kAudioFormatFlagIsPacked)
                              | static_cast<UInt32> (kAudioFormatFlagsNativeEndian);
    stream.Format.mBytesPerPacket = sizeof (float) * routingbridge::channels;
    stream.Format.mFramesPerPacket = 1;
    stream.Format.mBytesPerFrame = sizeof (float) * routingbridge::channels;
    stream.Format.mChannelsPerFrame = routingbridge::channels;
    stream.Format.mBitsPerChannel = 32;
    stream.Direction = aspl::Direction::Output;
    device->AddStreamAsync (stream);
    stream.Direction = aspl::Direction::Input;
    stream.Latency = routingbridge::loopbackDelay;
    device->AddStreamAsync (stream);

    auto handler = std::make_shared<LoopbackHandler>();
    device->SetControlHandler (handler);
    device->SetIOHandler (handler);
    aspl::PluginParameters pluginParameters;
    pluginParameters.Manufacturer = "RoutingBridge";
    auto plugin = std::make_shared<aspl::Plugin> (context, pluginParameters);
    plugin->AddDevice (device);
    return std::make_shared<aspl::Driver> (context, plugin);
}

extern "C" __attribute__((visibility("default")))
void* RoutingBridgeAudioFactory (CFAllocatorRef, CFUUIDRef typeUUID)
{
    if (typeUUID == nullptr || ! CFEqual (typeUUID, kAudioServerPlugInTypeUUID))
        return nullptr;
    static auto driver = createRoutingBridgeDriver();
    return driver->GetReference();
}
