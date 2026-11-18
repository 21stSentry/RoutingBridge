# Vendored driver dependency

`libASPL/` is an unmodified snapshot of [gavv/libASPL](https://github.com/gavv/libASPL)
at commit `633e0f70203edd87d320fc5a3cae901e1363aac5`, fetched 23 October 2026.
It provides Core Audio AudioServerPlugIn boilerplate for RoutingBridge's own
virtual device. The loopback transport and device configuration live in `Driver/`.

The upstream MIT license and both Apple sample-code license notices are retained
in the source snapshot and copied into the installed driver's Resources folder.
RoutingBridge builds the checked-in sources directly using `Driver/CMakeLists.txt`;
no dependency downloads or library installation are needed at build or runtime.
