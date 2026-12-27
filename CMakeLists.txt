cmake_minimum_required(VERSION 3.22)
project(Clondrums VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(Clondrums PRODUCT_NAME "Clondrums VST" FORMATS VST3
    IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE PLUGIN_MANUFACTURER_CODE Clnd PLUGIN_CODE Cld1)
target_sources(Clondrums PRIVATE Source/Plugin.cpp)
target_compile_definitions(Clondrums PUBLIC JUCE_USE_MP3AUDIOFORMAT=1 JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(Clondrums PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags)
