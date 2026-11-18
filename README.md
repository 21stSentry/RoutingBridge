# RoutingBridge

RoutingBridge is a macOS JUCE/Core Audio app with its own virtual audio device, routing twelve speaker channels from Apple Music or Dante Virtual Soundcard to a MOTU 1248. Its default routing matches the ADMPlayer Home setup documented in `../Audio/ADMPlayer/docs/CAPTAINS_LOG.md` (19 October 2026).

## Home routing

| Input | MOTU computer output | Destination |
| --- | --- | --- |
| 1–2 (L/R) | 1–2 | Aiyima A07 → front KEF L/R |
| 3 (C) | 3 | Physical center |
| 4 (LFE) | 4 | MiniDSP analog input → floor tiles |
| 5–12 | 5–12 | Sonance → surround/height speakers |
| L/R mono average | 15–16 | Headphone 2 → Mackie subwoofer |

The **L/R sum to Headphone 2 (15/16)** toggle starts enabled on first launch and remembers your choice. It sends `(L + R) / 2`, after front-channel trims, to both outputs. It only runs when the selected output device name contains `1248`. Outputs 15/16 are reserved while the feed is active; switch it off to use those matrix rows. Outputs 13/14 are unassigned by default. The app does not change MOTU hardware routing: Headphone 2 must already receive Computer 15/16, as documented in ADMPlayer. This feed has no software low-pass filter; the Mackie's crossover handles that.

The independent **L/R sum to 3** and **L/R sum to 4** toggles send the same processed `(L + R) / 2` signal to physical outputs 3 and 4. Both start off and are saved across launches. Each replaces that output's matrix route while enabled, so output 3 carries the sum instead of C and output 4 carries the sum instead of LFE under the default mapping. Its matrix row is reserved until the toggle is turned off, which restores the existing assignment. Both can run alongside Headphone 2 and work on any selected hardware output with enough channels. The test tone still bypasses these mix options.

## Apple Music and phantom center

**Phantom center** starts enabled on first launch. It adds the center input to each front at −3 dB, silences the logical center, then reduces all speaker channels by 6 dB to leave summing headroom while preserving their relative levels. At unity input trims, coherent full-scale L/R plus center remain below clipping. Positive trims can consume this margin. Turn phantom center off to restore the original level and physical-center route. This preference is saved.

The mix happens before the routing matrix, so any output assigned L or R receives the folded center; any output assigned C is silent while phantom center is on. The Headphone 2 average follows the processed L/R signal, including center and headroom. The test tone bypasses phantom center and still addresses all sixteen outputs.

To process Apple Music using RoutingBridge's own device:

1. Open RoutingBridge and click **Install audio device…**. This opens the bundled **RoutingBridge Audio** installer. Authenticate with your macOS administrator account and restart when the installer requests it. This is a one-time system driver installation; BlackHole and Dolby Audio Bridge are not required.
2. Reopen RoutingBridge with the MOTU connected. Select **1248** as the hardware output and click **Use app audio device**. This selects **RoutingBridge Audio** as the bridge input and as the Mac's default playback output. Leave the app running while listening.
3. Click **Audio MIDI Setup**, select **RoutingBridge Audio**, and confirm its speaker configuration is **7.1.4 Dolby Atmos Surround**. Its preferred layout is already the twelve-channel Atmos speaker order: **1 L, 2 R, 3 C, 4 LFE, 5 Ls, 6 Rs, 7 Lrs, 8 Rrs, 9 Ltf, 10 Rtf, 11 Ltr, 12 Rtr**. The remaining four device channels are unused by the speaker mix.
4. In Apple Music → Settings → Playback, set Dolby Atmos to **Automatic** and play an Atmos track. Leave **Phantom center** enabled in RoutingBridge and check the channel meters. The general multichannel virtual-device setup is documented in [APL's manual, page 26](https://apl-hud.com/wp-content/uploads/2024/10/Virtuoso_manual_v2_0_0_HighRes_compressed.pdf); RoutingBridge Audio replaces the third-party device used in that example. End-to-end Apple Music rendering with this new driver still needs verification after installation.

The path is **Apple Music → RoutingBridge Audio → RoutingBridge → MOTU**. Apple Music playing directly to MOTU bypasses the app. The driver transports decoded PCM; it does not decode Atmos. A stereo/binaural stream has no discrete center to fold. The driver exposes 16 input and 16 output channels, 32-bit float PCM, a fixed 48 kHz rate and a preferred 7.1.4 layout. Its 2,048-frame loopback delay adds about 43 ms, plus the app and hardware buffers. The app limits the rate selector to 48 kHz while this device is selected.

When RoutingBridge is closed, its virtual device remains installed but cannot forward audio to MOTU. Select **1248** directly as the Mac sound output for playback without the app. The app excludes its virtual device from hardware output choices to prevent a feedback loop.

The selected input is remembered. If unavailable, startup searches for RoutingBridge Audio, BlackHole 16ch, BlackHole 64ch, Dolby Audio Bridge, then Dante. Existing third-party drivers remain optional inputs. Only the explicit **Use app audio device** action changes the Mac playback output; normal launch does not. Apple Music settings and MOTU hardware routing are not changed. ADMPlayer's bass-management, EQ and calibration processing are not imported.

### Driver installation and removal

The app carries `RoutingBridgeAudio.pkg` in its Resources folder. The same package is built at `build-motu/Driver/RoutingBridgeAudio.pkg`. It installs only `RoutingBridgeAudio.driver` under `/Library/Audio/Plug-Ins/HAL` plus its macOS installer receipt; it never installs another audio product. Installation is fixed to that system path rather than relocating a development build. It requires administrator authentication and a restart so Core Audio can load it. These are normal macOS requirements for this driver, not an additional app account or service. See [Apple's Audio Server Plug-in documentation](https://developer.apple.com/documentation/coreaudio/creating-an-audio-server-driver-plug-in).

The local build ad-hoc signs the app and driver; the installer is unsigned and is not a notarized distribution package. The driver is built for the configured CMake architecture (the current local build is Intel x86_64). Build and sign the matching architecture before installing on another Mac.

To remove it, first switch the Mac output to MOTU or built-in speakers, close RoutingBridge, then remove `/Library/Audio/Plug-Ins/HAL/RoutingBridgeAudio.driver` using Finder with administrator authentication and restart. The app and source remain untouched. Re-running the bundled installer repairs or replaces this driver's installed files.

## Network input (version 2)

Stream up to 12 channels from a Home PC running Cubase to this Mac over the internet,
point to point, as uncompressed 32-bit float PCM. Transport is built on the vendored
[AOO](https://git.iem.at/aoo/aoo) library (jitter buffer, clock-drift resampling,
packet resend) over UDP.

**On the Mac (receiver):** tick **Network input** in RoutingBridge, choose a UDP port
(default 47100) and a jitter buffer (50 ms - 1 s). It replaces the audio input device
and feeds the same mixing, phantom-center and routing path. Open the audio device first;
changing the sample rate or buffer restarts the receiver automatically. The status line
shows packets received and dropouts.

**On the PC (sender):** build or install the **RoutingBridge Sender** VST3 (also built as a
standalone app). Insert it on a 12-channel (7.1.4 or 12 discrete) bus in Cubase; audio
passes through unchanged. Enter the Mac's address and the same port, then **Start streaming**.
The destination and streaming state are saved with the Cubase project.

**Connecting the two sites:** use a VPN such as Tailscale or WireGuard and enter the Mac's
VPN address in the sender. This avoids port forwarding and exposes no public port. There
is no encryption or authentication in this stream, so do not forward the UDP port to the
open internet.

**Bandwidth and latency:** 12 channels at 48 kHz is about 18 Mbps each way of audio
(plus about 3% overhead). The sender uses 1200-byte packets, safe across the internet.
Latency is the jitter-buffer setting plus the network delay; 100-200 ms is a reasonable start.
It is for listening and monitoring, not for playing in time.

Build: `cmake --build build-motu --target RoutingBridgeSender_VST3 RoutingBridgeSender_Standalone`.
The VST3 is in `build-motu/RoutingBridgeSender_artefacts/Release/VST3/`. Build the same
targets on Windows to get a Windows VST3 (see `SESSION_HANDOFF.md` for what is untested).

## Controls and limitations

- Select input/output devices, sample rate and buffer size. Startup restores/searches for a multichannel input and looks for `1248` output; an unavailable MOTU is reported rather than falling back to Dante output.
- The editable 16-output × 12-input matrix chooses one input per output. An input may feed multiple outputs.
- Peak meters show 12 inputs and 16 outputs.
- Speaker config provides output assignments and live input-channel trims. Reset restores the MOTU 1–12 map and zero trims. Only the first twelve speaker rows participate in routing.
- **MOTU test** replaces input audio with a 440 Hz tone on all sixteen outputs, including the headphone outputs.
- Click **Apply** in Speaker config to save output assignments, trims and delay-field values. Applied settings are restored when reopening the dialog and across launches. Matrix edits and the headphone-feed toggle are also saved; input selection and phantom-center state remain saved.
- Speaker delay values are retained, but delay processing remains inactive. Trims are limited to −60 through +20 dB.
- Each audio-device start/restart holds all app outputs silent for 100 ms and fades them in over the next 100 ms. This reduces abrupt software startup signals; hardware clock or device-opening pops still need a listening check.
- macOS microphone permission is required for audio input access, including virtual/Dante inputs. The build ad-hoc signs the app bundle.

## Build

JUCE defaults to `../Audio/JUCE`. Override the checkout path with `-DROUTINGBRIDGE_JUCE_DIR=/path/to/JUCE` if needed.

```sh
cmake -S . -B build-motu -DCMAKE_BUILD_TYPE=Release
cmake --build build-motu --parallel 4
mkdir -p ~/Applications
ditto build-motu/RoutingBridge_artefacts/Release/RoutingBridge.app ~/Applications/RoutingBridge.app
open ~/Applications/RoutingBridge.app
```

The Dock shortcut uses `~/Applications/RoutingBridge.app`. Quit the app before replacing that installed copy with a newer build using the `ditto` command above. Opening an app inside a build folder does not update the installed copy.

The build produces the app, its embedded installer and the driver bundle. Run the audio/driver checks (speaker settings saved to disk and reloaded, startup settling/fade, spatial mix, timestamped loopback, concurrent readers, channel formats/layouts, driver callback loopback and loading the actual driver bundle through its exported factory):

```sh
ctest --test-dir build-motu --output-on-failure
```

## Implementation

The `Driver/` target uses a pinned, vendored MIT-licensed libASPL snapshot for Core Audio AudioServerPlugIn interfaces; attribution and Apple notices ship in the installed driver. RoutingBridge owns the timestamped loopback transport and device setup. See `ThirdParty/README.md`. The driver uses preallocated storage, atomic samples and frame tags to reject stale/overwritten data and output silence on missing frames. It supports multiple read clients without consuming each other's data.

The current app engine uses one JUCE `AudioDeviceManager` with combined Core Audio input/output and one live `BridgeCallback`. It requests sixteen device inputs and outputs, applies input trims and phantom-center processing to twelve logical speaker channels, maps those to device outputs, and optionally writes the processed Headphone 2 sum. The DSP in `Source/SpatialMix.h` uses no dynamic allocation or locks in the audio callback. Older FIFO/resampling code remains in the source but is not used by the active audio path.
