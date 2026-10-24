# RoutingBridge

RoutingBridge is a macOS JUCE/Core Audio app that routes Dante Virtual Soundcard inputs 1–12 to a MOTU 1248. Its default routing matches the ADMPlayer Home setup documented in `../Audio/ADMPlayer/docs/CAPTAINS_LOG.md` (19 October 2026).

## Home routing

| Dante input | MOTU computer output | Destination |
| --- | --- | --- |
| 1–2 (L/R) | 1–2 | Aiyima A07 → front KEF L/R |
| 3 (C) | 3 | Physical center |
| 4 (LFE) | 4 | MiniDSP analog input → floor tiles |
| 5–12 | 5–12 | Sonance → surround/height speakers |
| L/R mono average | 15–16 | Headphone 2 → Mackie subwoofer |

The **L/R sum to Headphone 2 (15/16)** toggle starts enabled and sends `(L + R) / 2`, after front-channel trims, to both outputs. It only runs when the selected output device name contains `1248`. Outputs 15/16 are reserved while the feed is active; switch it off to use those matrix rows. Outputs 13/14 are unassigned by default. The app does not change MOTU hardware routing: Headphone 2 must already receive Computer 15/16, as documented in ADMPlayer. This feed has no software low-pass filter; the Mackie's crossover handles that.

RoutingBridge passes the center input to output 3. ADMPlayer's phantom-center, bass-management, EQ and calibration processing are not imported.

## Controls and limitations

- Select input/output devices, sample rate and buffer size. Startup looks for Dante input and `1248` output; an unavailable MOTU is reported rather than falling back to Dante output.
- The editable 16-output × 12-input matrix chooses one input per output. An input may feed multiple outputs.
- Peak meters show 12 inputs and 16 outputs.
- Speaker config provides output assignments and live input-channel trims. Reset restores the MOTU 1–12 map and zero trims. Only the first twelve speaker rows participate in routing.
- **MOTU test** replaces input audio with a 440 Hz tone on all sixteen outputs, including the headphone outputs.
- Speaker delay fields are UI-only. Routing, trims and the headphone-feed toggle are not persisted across launches.
- macOS microphone permission is required for Dante input. The build ad-hoc signs the app bundle.

## Build

JUCE defaults to `../Audio/JUCE`. Override the checkout path with `-DROUTINGBRIDGE_JUCE_DIR=/path/to/JUCE` if needed.

```sh
cmake -S . -B build-motu -DCMAKE_BUILD_TYPE=Release
cmake --build build-motu --parallel 4
open build-motu/RoutingBridge_artefacts/Release/RoutingBridge.app
```

Run the standalone headphone-feed checks:

```sh
c++ -std=c++20 -Wall -Wextra -pedantic Tests/HeadphoneFeedTests.cpp -o /tmp/routingbridge-headphone-tests
/tmp/routingbridge-headphone-tests
```

## Implementation

The current engine uses one JUCE `AudioDeviceManager` with combined Core Audio input/output and one live `BridgeCallback`. It requests sixteen device inputs and outputs, copies the twelve mapped inputs to the selected outputs, applies input trims, and optionally writes the Headphone 2 sum. Older FIFO/resampling code remains in the source but is not used by the active audio path.
