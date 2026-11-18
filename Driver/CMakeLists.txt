# Build the pinned, vendored library directly. Upstream's optional generators,
# examples, downloads, install rules and source-tree writes are not needed here.
file(GLOB ASPL_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/src/*.cpp")
add_library(RoutingBridgeASPL STATIC ${ASPL_SOURCES})
target_include_directories(RoutingBridgeASPL SYSTEM PUBLIC "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/include")
set_target_properties(RoutingBridgeASPL PROPERTIES CXX_STANDARD 17)
target_link_libraries(RoutingBridgeASPL PUBLIC "-framework CoreFoundation")
set_target_properties(RoutingBridgeASPL PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(RoutingBridgeAudio MODULE Driver.cpp)
target_link_libraries(RoutingBridgeAudio PRIVATE RoutingBridgeASPL)
set_target_properties(RoutingBridgeAudio PROPERTIES
    BUNDLE TRUE BUNDLE_EXTENSION driver PREFIX "" SUFFIX ""
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in")
add_custom_command(TARGET RoutingBridgeAudio POST_BUILD
    COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:RoutingBridgeAudio>"
    VERBATIM)

set(PACKAGE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/package-root")
set(DRIVER_PACKAGE "${CMAKE_CURRENT_BINARY_DIR}/RoutingBridgeAudio.pkg")
configure_file(Distribution.xml.in "${CMAKE_CURRENT_BINARY_DIR}/Distribution.xml" COPYONLY)
add_custom_command(OUTPUT "${DRIVER_PACKAGE}"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${PACKAGE_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PACKAGE_ROOT}/Library/Audio/Plug-Ins/HAL"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "$<TARGET_BUNDLE_DIR:RoutingBridgeAudio>"
        "${PACKAGE_ROOT}/Library/Audio/Plug-Ins/HAL/RoutingBridgeAudio.driver"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "${PACKAGE_ROOT}/Library/Audio/Plug-Ins/HAL/RoutingBridgeAudio.driver/Contents/Resources"
    COMMAND "${CMAKE_COMMAND}" -E copy
        "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/LICENSE"
        "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/LICENSE.apple2012"
        "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/LICENSE.apple2020"
        "${PACKAGE_ROOT}/Library/Audio/Plug-Ins/HAL/RoutingBridgeAudio.driver/Contents/Resources"
    COMMAND codesign --force --sign - "${PACKAGE_ROOT}/Library/Audio/Plug-Ins/HAL/RoutingBridgeAudio.driver"
    COMMAND pkgbuild --root "${PACKAGE_ROOT}" --identifier com.routingbridge.audio.pkg
        --version 1.0.0 --install-location / --ownership recommended
        --component-plist "${CMAKE_CURRENT_SOURCE_DIR}/Components.plist"
        "${CMAKE_CURRENT_BINARY_DIR}/RoutingBridgeAudio-component.pkg"
    COMMAND productbuild --distribution "${CMAKE_CURRENT_BINARY_DIR}/Distribution.xml"
        --package-path "${CMAKE_CURRENT_BINARY_DIR}"
        --resources "${CMAKE_CURRENT_SOURCE_DIR}/InstallerResources" "${DRIVER_PACKAGE}"
    DEPENDS RoutingBridgeAudio Distribution.xml.in Components.plist InstallerResources/Welcome.html
        "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/LICENSE"
        "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/LICENSE.apple2012"
        "${PROJECT_SOURCE_DIR}/ThirdParty/libASPL/LICENSE.apple2020"
    VERBATIM)
add_custom_target(RoutingBridgeAudioPackage DEPENDS "${DRIVER_PACKAGE}")
set(ROUTINGBRIDGE_AUDIO_PACKAGE "${DRIVER_PACKAGE}" PARENT_SCOPE)
