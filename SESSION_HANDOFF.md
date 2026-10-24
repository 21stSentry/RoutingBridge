# Session Handoff — MOTU update

Date: 2026-10-23 PDT

## Current state

- Output interface is now MOTU 1248 (Core Audio device name `1248`).
- Startup and Speaker config Reset use Dante 1–12 → MOTU 1–12, replacing the Orion map.
- Source: `../Audio/ADMPlayer/docs/CAPTAINS_LOG.md`, current Home setup dated 19 October 2026. The saved ADMPlayer preferences snapshot does not contain explicit speaker-map/trim/delay keys; the documented wiring and ADMPlayer's default 1:1 mapping are used.
- Output 3 retains the center path; output 4 feeds MiniDSP/floor tiles; 5–12 feed Sonance.
- New default-on L/R sum toggle duplicates `(L + R) / 2` after input trims to Computer 15/16, which the existing MOTU hardware routing sends to Headphone 2/Mackie. It only activates for device names containing `1248`, and reserves matrix rows 15/16 while active. Outputs 13/14 start unassigned.
- No ADMPlayer phantom-center, EQ, bass-management or calibration DSP is imported.
- UI labels and the test-tone control now reference MOTU. Test tone still plays on all sixteen outputs.
- The active path remains one combined JUCE/Core Audio manager and `BridgeCallback`; older FIFO/resampling code is unused.
- Speaker delay remains UI-only. Settings, including the new toggle, are not persisted.
- JUCE now lives in `../Audio/JUCE`; CMake exposes `ROUTINGBRIDGE_JUCE_DIR` to override it.
- Fresh Release build directory: `build-motu`. See README for build/run and standalone audio-check commands.
- Verification: fresh Release build succeeded, code signature verified, app launched and stayed running without connected audio hardware, standalone HeadphoneFeed checks passed normally and with UndefinedBehaviorSanitizer. AddressSanitizer executable exited with signal 4 before producing diagnostics; ASan coverage is not claimed.
- This Mac currently lists neither Dante Virtual Soundcard nor MOTU 1248. Live Dante-to-MOTU playback and listening/calibration need hardware verification.

---

The following is historical Orion session context; its device names, mapping and JUCE path have been superseded above.

# Session Handoff

Date: 2026-04-30 PDT

## Workspace

```sh
/Users/michaeldevin/Documents/AI/RoutingBridge
```

JUCE checkout expected by CMake:

```sh
/Users/michaeldevin/Documents/AI/JUCE
```

Build/run:

```sh
cmake -S . -B build
cmake --build build
open build/RoutingBridge_artefacts/RoutingBridge.app
```

The folder is not a git repository.

## Current App State

RoutingBridge is a macOS JUCE/Core Audio app that routes Dante Virtual Soundcard input to Antelope Orion 32 output.

Current important behavior:

- Uses one JUCE `AudioDeviceManager` opened as a combined Core Audio device:
  - input: Dante Virtual Soundcard, 16 channels requested
  - output: Orion 32, 16 channels requested
- Routes the first 12 Dante inputs into a 16-output Orion routing matrix.
- GUI includes:
  - Dante input selector
  - Orion output selector
  - sample-rate selector
  - buffer-size selector
  - Orion test tone toggle
  - 12 Dante input meters
  - 16 Orion output meters
  - editable 16x12 output routing matrix
  - `Speaker config` page modeled after ADMPlayer
- `Speaker config` page includes 16 ITU labels:
  - `L, R, C, LFE, Ls, Rs, Lrs, Rrs, Ltf, Rtf, Ltr, Rtr, Tfc, Tbc, Lw, Rw`
  - output selector: `None` or Orion outputs `1-16`
  - trim in dB, applied live as gain
  - delay field is visible for ADMPlayer parity but is not wired into DSP yet
  - reset restores the ADMPlayer Orion map
  - apply updates the live routing matrix immediately

## ADMPlayer Mapping Incorporated

Pulled from:

```sh
/Users/michaeldevin/Documents/AI/ADMPlayer
```

ADMPlayer saved Orion speaker map from `com.admplayer.ADMPlayer`:

```text
Input 1  -> Orion Out 2
Input 2  -> Orion Out 6
Input 3  -> Orion Out 3
Input 4  -> Orion Out 4
Input 5  -> Orion Out 10
Input 6  -> Orion Out 9
Input 7  -> Orion Out 12
Input 8  -> Orion Out 11
Input 9  -> Orion Out 13
Input 10 -> Orion Out 14
Input 11 -> Orion Out 15
Input 12 -> Orion Out 16
```

This is the startup/default matrix. The GUI remains editable because some Orion physical outputs are broken.

## Key Fixes From This Session

- Dante input initially showed valid callbacks/channels but all-zero samples.
- Reaper could record Dante correctly, proving Dante routing and DVS were good.
- Root cause was macOS microphone/TCC privacy with an unsigned app bundle:
  - Core Audio opened and delivered callbacks, but input samples were privacy-muted to zeros.
- Added post-build ad-hoc signing in `CMakeLists.txt`:

```cmake
codesign --force --deep --sign - "$<TARGET_BUNDLE_DIR:RoutingBridge>"
```

- Reset microphone permission with:

```sh
tccutil reset Microphone com.routingbridge.app
```

- Relaunching the signed app and allowing microphone access fixed Dante input meters/audio.

## Current Verification

Verified:

- `cmake --build build` succeeds.
- Signed app launches.
- Dante input meters move after microphone permission is allowed.
- Orion test tone works.
- Routing matrix is seeded from ADMPlayer map.
- Debug-only DVS probe and 16-channel scan meters were removed.

## Notes / Remaining Work

- The `Speaker config` delay field is UI-only for now. To finish it, add per-input delay lines in the live audio callback.
- Route/trim settings are not persisted by RoutingBridge yet.
- Current `Speaker config` trim applies as input-channel gain when that input is routed to an output.
- There is still older unused FIFO/resampling code in `Source/Main.cpp` from the initial two-manager design. The active path is the single combined `BridgeCallback`.
- If Dante returns to all-zero samples after rebuilds, check:
  - bundle is still signed: `codesign -dv --verbose=4 build/RoutingBridge_artefacts/RoutingBridge.app`
  - macOS microphone permission for RoutingBridge is allowed
  - app was relaunched after signing/permission reset

## Useful Commands

Check app signing:

```sh
codesign -dv --verbose=4 build/RoutingBridge_artefacts/RoutingBridge.app
```

Reset microphone permission:

```sh
tccutil reset Microphone com.routingbridge.app
```

Check relevant running apps:

```sh
pgrep -fl 'REAPER|RoutingBridge|Dante'
```
