cmake_minimum_required(VERSION 3.22)

project(RoutingBridge VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# AOO network audio library (PCM only; no Opus)
set(AOO_USE_OPUS OFF CACHE BOOL "" FORCE)
set(AOO_INSTALL_LIBRARY OFF CACHE BOOL "" FORCE)
set(AOO_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(AOO_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
add_subdirectory(ThirdParty/aoo EXCLUDE_FROM_ALL)

set(ROUTINGBRIDGE_JUCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../Audio/JUCE" CACHE PATH "Path to the JUCE checkout")
add_subdirectory("${ROUTINGBRIDGE_JUCE_DIR}" JUCE)

juce_add_gui_app(RoutingBridge
    PRODUCT_NAME "RoutingBridge"
    COMPANY_NAME "RoutingBridge"
    BUNDLE_ID "com.routingbridge.app"
    ICON_BIG "${CMAKE_CURRENT_LIST_DIR}/Assets/AppIcon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "RoutingBridge needs audio input access to receive multichannel virtual audio or Dante channels."
)

target_sources(RoutingBridge
    PRIVATE
        Source/Main.cpp
)

target_compile_definitions(RoutingBridge
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:RoutingBridge,JUCE_PRODUCT_NAME>"
        JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}"
)

target_link_libraries(RoutingBridge
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        aoo
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

# RoutingBridge Sender: VST3 for Cubase on the PC (and a standalone app).
juce_add_plugin(RoutingBridgeSender
    PRODUCT_NAME "RoutingBridge Sender"
    COMPANY_NAME "RoutingBridge"
    BUNDLE_ID "com.routingbridge.sender"
    PLUGIN_MANUFACTURER_CODE Rbrg
    PLUGIN_CODE Rbsn
    FORMATS VST3 Standalone
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "RoutingBridge Sender streams the audio input you choose to RoutingBridge."
)
target_sources(RoutingBridgeSender PRIVATE Sender/PluginEntry.cpp)
target_compile_definitions(RoutingBridgeSender PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(RoutingBridgeSender
    PRIVATE juce::juce_audio_utils aoo
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

if(APPLE)
    add_subdirectory(Driver)
    add_dependencies(RoutingBridge RoutingBridgeAudioPackage)
    set_property(TARGET RoutingBridge APPEND PROPERTY LINK_DEPENDS "${ROUTINGBRIDGE_AUDIO_PACKAGE}")
    add_custom_command(TARGET RoutingBridge POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ROUTINGBRIDGE_AUDIO_PACKAGE}"
            "$<TARGET_BUNDLE_DIR:RoutingBridge>/Contents/Resources/RoutingBridgeAudio.pkg"
        COMMAND codesign --force --deep --sign - "$<TARGET_BUNDLE_DIR:RoutingBridge>"
        VERBATIM
    )
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(SpeakerSettingsTests Tests/SpeakerSettingsTests.cpp)
    target_link_libraries(SpeakerSettingsTests PRIVATE juce::juce_data_structures)
    target_compile_definitions(SpeakerSettingsTests PRIVATE JUCE_USE_CURL=0)
    add_test(NAME SpeakerSettingsTests COMMAND SpeakerSettingsTests)
    add_executable(NetworkAudioTests Tests/NetworkAudioTests.cpp)
    target_link_libraries(NetworkAudioTests PRIVATE juce::juce_core aoo)
    target_compile_definitions(NetworkAudioTests PRIVATE JUCE_USE_CURL=0)
    add_test(NAME NetworkAudioTests COMMAND NetworkAudioTests)
    add_executable(SenderPluginTests Tests/SenderPluginTests.cpp)
    target_link_libraries(SenderPluginTests PRIVATE juce::juce_audio_processors aoo)
    target_compile_definitions(SenderPluginTests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
    add_test(NAME SenderPluginTests COMMAND SenderPluginTests)
    add_executable(StartupEnvelopeTests Tests/StartupEnvelopeTests.cpp)
    add_test(NAME StartupEnvelopeTests COMMAND StartupEnvelopeTests)
    add_executable(SpatialMixTests Tests/SpatialMixTests.cpp)
    add_test(NAME SpatialMixTests COMMAND SpatialMixTests)
    add_executable(LoopbackBufferTests Tests/LoopbackBufferTests.cpp)
    add_test(NAME LoopbackBufferTests COMMAND LoopbackBufferTests)
    if(APPLE)
        add_executable(VirtualDriverTests Tests/VirtualDriverTests.cpp Driver/Driver.cpp)
        target_link_libraries(VirtualDriverTests PRIVATE RoutingBridgeASPL)
        add_dependencies(VirtualDriverTests RoutingBridgeAudio)
        add_test(NAME VirtualDriverTests COMMAND VirtualDriverTests "$<TARGET_BUNDLE_DIR:RoutingBridgeAudio>")
    endif()
endif()
