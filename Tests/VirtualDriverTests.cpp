#include "../Driver/Driver.h"
#include "../Driver/LoopbackBuffer.h"
#include <cstdlib>
#include <iostream>

void require (bool ok, const char* message)
{
    if (! ok) { std::cerr << message << '\n'; std::exit (1); }
}

int main(int argc, char** argv)
{
    require (argc == 2, "built driver bundle path is required");
    const std::string path (argv[1]);
    auto url = CFURLCreateFromFileSystemRepresentation (nullptr,
        reinterpret_cast<const UInt8*> (path.data()), static_cast<CFIndex> (path.size()), true);
    auto bundle = CFBundleCreate (nullptr, url);
    CFRelease (url);
    require (bundle != nullptr, "loadable driver bundle");
    using Factory = void* (*)(CFAllocatorRef, CFUUIDRef);
    auto factory = reinterpret_cast<Factory> (CFBundleGetFunctionPointerForName (bundle, CFSTR ("RoutingBridgeAudioFactory")));
    require (factory != nullptr, "exported driver factory");
    require (factory (nullptr, nullptr) == nullptr, "invalid factory request");
    auto reference = static_cast<AudioServerPlugInDriverRef> (factory (nullptr, kAudioServerPlugInTypeUUID));
    require (reference != nullptr, "Core Audio driver interface");
    AudioObjectPropertyAddress address { kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal,
                                        kAudioObjectPropertyElementMain };
    require ((*reference)->HasProperty (reference, kAudioObjectPlugInObject, 0, &address), "HAL property dispatch");
    UInt32 bytes = 0;
    require ((*reference)->GetPropertyDataSize (reference, kAudioObjectPlugInObject, 0, &address,
                                               0, nullptr, &bytes) == 0 && bytes == sizeof (AudioObjectID),
             "HAL device enumeration");
    auto driver = createRoutingBridgeDriver();
    require (driver->GetPlugin()->GetDeviceCount() == 1, "one virtual device");
    auto device = driver->GetPlugin()->GetDeviceByIndex (0);
    require (device->GetName() == "RoutingBridge Audio", "device name");
    require (device->GetDeviceUID() == "com.routingbridge.audio.device", "persistent UID");
    require (device->GetNominalSampleRate() == 48000, "48 kHz clock");
    require (device->GetPreferredChannelCount() == 12, "7.1.4 preferred layout");
    auto labels = device->GetPreferredChannels();
    require (labels[2].mChannelLabel == kAudioChannelLabel_Center, "center on channel 3");
    require (labels[8].mChannelLabel == kAudioChannelLabel_LeftTopFront, "top-front on channel 9");
    require (labels[11].mChannelLabel == kAudioChannelLabel_RightTopRear, "top-rear on channel 12");
    auto input = device->GetStreamByIndex (aspl::Direction::Input, 0);
    auto output = device->GetStreamByIndex (aspl::Direction::Output, 0);
    require (input && output, "input and output streams");
    require (input->GetChannelCount() == 16 && output->GetChannelCount() == 16, "16-channel streams");
    require (output->GetPhysicalFormat().mFormatFlags & kAudioFormatFlagIsFloat, "float PCM");
    require (input->GetLatency() == routingbridge::loopbackDelay, "reported input latency");
    require (device->GetControlHandler()->OnStartIO() == 0, "start IO");
    std::array<float, 16 * 32> written, read;
    for (size_t i = 0; i < written.size(); ++i) written[i] = static_cast<float> (i) / 512;
    device->GetIOHandler()->OnWriteMixedOutput (output, 0, 0, written.data(), sizeof (written));
    device->GetIOHandler()->OnReadClientInput (nullptr, input, 0, routingbridge::loopbackDelay,
                                              read.data(), sizeof (read));
    require (read == written, "driver IO callbacks preserve all channels");
    device->GetControlHandler()->OnStopIO();
    device->GetControlHandler()->OnStartIO();
    device->GetIOHandler()->OnReadClientInput (nullptr, input, 0, routingbridge::loopbackDelay,
                                              read.data(), sizeof (read));
    for (auto sample : read) require (sample == 0, "restart silence");
    std::cout << "Virtual driver checks passed\n";
    CFRelease (bundle);
}
