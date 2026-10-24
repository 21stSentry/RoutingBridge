cmake_minimum_required(VERSION 3.22)

project(RoutingBridge VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ROUTINGBRIDGE_JUCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../Audio/JUCE" CACHE PATH "Path to the JUCE checkout")
add_subdirectory("${ROUTINGBRIDGE_JUCE_DIR}" JUCE)

juce_add_gui_app(RoutingBridge
    PRODUCT_NAME "RoutingBridge"
    COMPANY_NAME "RoutingBridge"
    BUNDLE_ID "com.routingbridge.app"
    ICON_BIG "${CMAKE_CURRENT_LIST_DIR}/Assets/AppIcon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "RoutingBridge needs audio input access to receive Dante Virtual Soundcard channels."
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
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

if(APPLE)
    add_custom_command(TARGET RoutingBridge POST_BUILD
        COMMAND codesign --force --deep --sign - "$<TARGET_BUNDLE_DIR:RoutingBridge>"
        VERBATIM
    )
endif()
