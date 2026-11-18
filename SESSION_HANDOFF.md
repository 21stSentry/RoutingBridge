# Network input and Sender (version 2) — 18 November 2026

- Version 2.0.0. Version 1 is tagged `v1-final`. Upstream AOO (`dc2a5be`, BSD) vendored in `ThirdParty/aoo`, PCM only; see `ThirdParty/README.md`.
- `Source/NetworkAudio.h`: `networkAudio::Receiver` (AOO sink) and `Sender` (AOO source) over one UDP socket each, with a network thread. Audio-thread calls never allocate or lock. Sending uses raw `sendto` on the socket handle, because JUCE's host/port `write()` does a lookup per packet and was far too slow.
- App: **Network input** toggle, port field and jitter-buffer choice. Replaces the device input, auto-restarts when the device rate or buffer changes. Port and latency are saved in the settings file.
- `Sender/`: VST3 + standalone "RoutingBridge Sender" (12-ch 7.1.4 or discrete, pass-through, re-blocks any host block size into fixed 256-frame AOO blocks). Saves host/port/streaming in plugin state.
- Tests (all 7 CTest suites pass): NetworkAudioTests (idle/stopped silence, port in use, real-time 12-channel loopback at two jitter settings with zero bad samples, 2% packet loss with 0.000% bad samples), SenderPluginTests (real processor with host blocks of 480 and 333, both layouts, pass-through, state round trip, bad address/state/layout).
- Not verified: no live test over a real internet link; no Cubase run; the Windows build of the sender was never compiled (Windows `sendto`/winsock path is untested); no listening test; the installed app in `~/Applications` was NOT updated this session.
- Quirk on this Mac: a UDP `sendto` costs about 350 us per packet (even to loopback; receiving is about 52 us). Irrelevant to the receiver role, but it limits loopback tests, which therefore use 4000-byte packets. The sender plugin defaults to 1200 bytes for the internet.
- No encryption or authentication on the stream: use a VPN.

---

# L/R sum options for outputs 3 and 4 — 28 October 2026

- Release build passed; installed to `~/Applications/RoutingBridge.app`. Build/installed signatures and executable hashes verified. Previous installed app backup: `/Users/michaeldevin/Library/Application Support/RoutingBridge/Backups/RoutingBridge-before-LR-sum-20261028-214923.app`. No live audio listening test.

- Added independent main-window toggles **L/R sum to 3** and **L/R sum to 4**. Both default off, persist inside speakerConfiguration XML, and older settings default them off.
- Each replaces the physical output's route with the processed `(L + R) / 2`, after input trims and phantom-center folding/headroom. Both coexist with the existing Headphone 2 sum. Under the default map these replace C on 3 and LFE on 4; no C/LFE is mixed in separately. Test tone still bypasses the mix.
- Active sum rows are disabled in the matrix with explanatory tooltips. The underlying assignments are preserved and resume when a sum is disabled. These two options work on any selected output device with the corresponding channel available.
- SpatialMixTests cover every combination of the new toggles, phantom center on/off, trims, HP2 coexistence, restoring routes, short devices and null/missing channels. SpeakerSettingsTests cover saving/restoring both choices, independent choices and old settings. All five CTest suites pass.

---

# Speaker settings and startup transient — 28 October 2026

- Speaker config Apply now writes routing, all 16 trim values and all delay-field values to one versioned XML preference in the existing RoutingBridge settings file. Defaults remain MOTU 1–12 with unity trims; invalid saved values are rejected.
- Dialog reopening restores the applied trims and delays instead of resetting them to zero. Delay fields explicitly say inactive: values are retained, but delay DSP is still not implemented. Trim entry is bounded to −60 through +20 dB.
- Matrix edits persist the full output-to-input mapping, including an input feeding multiple outputs. The Headphone 2 toggle is also remembered. Write failures from Speaker config and matrix edits surface in the main status.
- The active audio callback is registered before selecting/opening the devices. Every device start/restart resets an envelope that holds all app outputs silent for 100 ms and fades in over 100 ms, including HP2 and test tone. Hardware/clock transients outside the app callback still need a live listening check; no claim that the reported pop is conclusively eliminated.
- Added SpeakerSettingsTests (actual temporary PropertiesFile save/reload, duplicate routes, all speaker fields, missing/invalid/unknown settings) and StartupEnvelopeTests (44.1/48/96 kHz, callback boundaries, channel balance, null channels and restart). All five CTest suites pass.
- Release build succeeded and was copied to `~/Applications/RoutingBridge.app`; build and installed signatures verify, and installed executable hash matches the build. Previous app is backed up at `~/Library/Application Support/RoutingBridge/Backups/RoutingBridge-before-speaker-save-20261028-213349.app`. App was not launched for a hardware listening test.

---

# Installed app and Dock — 24 October 2026

- Latest app installed at `~/Applications/RoutingBridge.app`.
- Dock was pinned to the old `build/RoutingBridge_artefacts/RoutingBridge.app`; its entry now points to the installed app. Old bookmark/mtime metadata was removed and Dock restarted.
- Dock preference backup is under `~/Library/Application Support/RoutingBridge/Backups/`.
- After future builds, quit the running app and copy `build-motu/RoutingBridge_artefacts/Release/RoutingBridge.app` to `~/Applications/RoutingBridge.app` with `ditto` before relaunching. See README. Merely rebuilding/opening the build artifact does not update the Dock's installed app.

---

# Session Handoff — Built-in virtual audio device

Date: 2026-10-23 PDT

- RoutingBridge now builds its own `RoutingBridge Audio` Core Audio AudioServerPlugIn device. No third-party virtual audio app needs installing.
- `Driver/Driver.cpp` uses the pinned vendored libASPL interfaces (`ThirdParty/README.md`). 16 input/output channels, fixed 48 kHz interleaved float32, 12-channel preferred 7.1.4 layout with C on 3.
- `Driver/LoopbackBuffer.h`: preallocated timestamp-addressed loopback, 16,384-frame storage, 2,048-frame delay (~43 ms), atomic sample bits/frame tags, multiple non-consuming readers, stale/missing frames become silence. Resets on first-client IO start.
- CMake builds a driver bundle and installer package; packages include MIT and Apple license notices. The package is embedded in the app before ad-hoc signing. Installer fixes the destination to `/Library/Audio/Plug-Ins/HAL/RoutingBridgeAudio.driver`, uses root:wheel ownership, and requests a restart. It is a local unsigned installer, not notarized distribution.
- UI: Install audio device opens the embedded package in macOS Installer. Use app audio device selects it as app input and Mac default playback output (only when a hardware output is open). Audio MIDI Setup opens Apple's configuration app. No driver is silently installed, no audio server is killed, and no default output is changed on launch.
- Installer authentication cannot be supplied by the agent (`sudo -n` requires a password). System installation and live Apple Music/MOTU routing remain to be verified after the user authenticates and restarts.
- The driver is excluded from hardware output choices to avoid feedback. The input selector remembers choices and otherwise prefers the built-in device before optional third-party/Dante inputs. Built-in input restricts the sample-rate selector to 48 kHz.
- Startup now configures input/output together, initially opening neither, avoiding accidental use of built-in microphone/speakers while looking for the requested devices.
- Verification: Release app/driver/package build passed; all three CTest suites passed; standalone loopback tests also passed UndefinedBehaviorSanitizer. The actual .driver bundle loads through its factory and answers the HAL device-list property. App and staged driver signatures verify, the embedded installer exactly matches the built package, and app launch succeeded. No system driver installation or live Apple Music/MOTU playback is claimed.
- Tests: SpatialMixTests, LoopbackBufferTests (including simultaneous readers/writer), VirtualDriverTests (formats/layouts, real IO handler loopback/restart, actual bundle loading and HAL function-table property dispatch). See README for build/install/use/removal steps.

---

The following records earlier stages; external virtual-device requirements and the prior initial device-opening behavior are superseded above.

# Session Handoff — Phantom center update

Date: 2026-10-23 PDT

- Local Git repository initialized. MOTU baseline committed as `98462c0` before phantom-center changes; build directories are ignored.
- `Source/SpatialMix.h` is the live DSP for mapping, trims, phantom center and Headphone 2. It replaces `HeadphoneFeed.h` and the old callback's direct-copy implementation.
- Phantom center defaults on: trim inputs, add C at -3 dB to L/R, zero logical C, apply -6 dB across all logical speaker channels, then map to physical outputs. Any route assigned C is silent. Headphone 2 follows processed L/R including folded C. Test tone bypasses processing.
- UI toggle shows headroom; matrix headers show logical speaker labels, and tooltips explain processing.
- Input device choice and phantom-center toggle are saved in JUCE user settings under `~/Library/Application Support/RoutingBridge/`. Other routing/trim/HP2 settings remain session-only.
- Startup restores an available saved input, otherwise searches BlackHole 16ch, BlackHole 64ch, Dolby Audio Bridge, then Dante. No generic microphone or stereo virtual device is auto-selected.
- Apple Music must feed a multichannel virtual device configured as 7.1.4 with expected channel assignments; RoutingBridge cannot capture audio playing directly to MOTU. See README setup steps. No macOS, Apple Music or hardware routing settings are changed automatically.
- Verification: Release build passed without new compiler warnings, CTest passed, UndefinedBehaviorSanitizer DSP run passed, signature verification passed, and the app launched successfully. Live Apple Music/virtual-device/MOTU playback remains unverified. Implementation is left uncommitted relative to the requested baseline checkpoint.
- `SpatialMixTests` is registered with CTest. It checks isolated C, headroom with coherent full-scale inputs, direct bypass, remapping/trims, HP2 consistency, invalid routes, missing inputs and null/short device buffers. It uses explicit checks, including in Release builds.

---

The following documents the preceding MOTU baseline. Its lack of phantom-center support and tests has been superseded above.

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
