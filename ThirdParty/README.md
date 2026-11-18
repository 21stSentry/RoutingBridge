# Vendored driver dependency

`libASPL/` is an unmodified snapshot of [gavv/libASPL](https://github.com/gavv/libASPL)
at commit `633e0f70203edd87d320fc5a3cae901e1363aac5`, fetched 23 October 2026.
It provides Core Audio AudioServerPlugIn boilerplate for RoutingBridge's own
virtual device. The loopback transport and device configuration live in `Driver/`.

The upstream MIT license and both Apple sample-code license notices are retained
in the source snapshot and copied into the installed driver's Resources folder.
RoutingBridge builds the checked-in sources directly using `Driver/CMakeLists.txt`;
no dependency downloads or library installation are needed at build or runtime.

# Vendored network audio dependency

`aoo/` is an unmodified snapshot of upstream [AOO](https://git.iem.at/aoo/aoo)
(Audio over OSC) at commit `dc2a5be2962ba02d6cebe297f31f2774f34e7bc7`
(11 October 2024), fetched 18 November 2026. It provides the network audio
source/sink with jitter buffer, clock-drift correction and packet resend used
for RoutingBridge's network input.

Only the library sources are kept: `aoo/`, `common/`, `include/`, `cmake/`,
`deps/oscpack`, `deps/md5` and the top-level CMakeLists. The Opus and PortAudio
submodules, examples, tests, Pd/SC bindings and docs are omitted. RoutingBridge
builds it PCM-only (`AOO_USE_OPUS=OFF`). Verified to build standalone on macOS.
License: Standard Improved BSD (`aoo/LICENSE`); keep it with any distribution.
