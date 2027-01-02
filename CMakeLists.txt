cmake_minimum_required(VERSION 3.22)

project(LightHost VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Static MSVC runtime so the .exe runs without the VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
set(LIGHTHOST_JUCE_DIR "" CACHE PATH "Path to a local JUCE checkout (empty = download JUCE 8 automatically)")
set(LIGHTHOST_VST2_SDK "" CACHE PATH "Path to the VST2 SDK (folder that contains pluginterfaces/vst2.x). Empty = no VST2 hosting")
set(LIGHTHOST_ASIO_SDK "" CACHE PATH "Windows only: path to the Steinberg ASIO SDK (folder that contains common/iasiodrv.h). Empty = no ASIO")

# ---------------------------------------------------------------------------
# JUCE
# ---------------------------------------------------------------------------
if(LIGHTHOST_JUCE_DIR)
    add_subdirectory(${LIGHTHOST_JUCE_DIR} JUCE EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.10
        GIT_SHALLOW    ON)
    FetchContent_MakeAvailable(JUCE)
endif()

# ---------------------------------------------------------------------------
# App
# ---------------------------------------------------------------------------
juce_add_gui_app(LightHost
    PRODUCT_NAME        "Light Host"
    COMPANY_NAME        "LightHost"
    BUNDLE_ID           "com.lighthost.app"
    VERSION             ${PROJECT_VERSION}
    ICON_BIG            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icon.png"
    NEEDS_CURL          FALSE
    NEEDS_WEB_BROWSER   FALSE)

set_target_properties(LightHost PROPERTIES OUTPUT_NAME "LightHost")
juce_generate_juce_header(LightHost)

target_sources(LightHost PRIVATE
    Source/Main.cpp
    Source/AudioEngine.cpp
    Source/EngineChains.cpp
    Source/EngineRoutes.cpp
    Source/EngineState.cpp
    Source/EngineProcess.cpp
    Source/MainComponent.cpp
    Source/LevelMeter.cpp
    Source/ChainView.cpp
    Source/OutputsView.cpp
    Source/SettingsView.cpp
    Source/PluginWindow.cpp
    Source/Theme.cpp)

target_include_directories(LightHost PRIVATE Source)

set(LIGHTHOST_HOST_VST2 0)
if(LIGHTHOST_VST2_SDK)
    set(LIGHTHOST_HOST_VST2 1)
    target_include_directories(LightHost PRIVATE "${LIGHTHOST_VST2_SDK}")
endif()

set(LIGHTHOST_HOST_LV2 0)
set(LIGHTHOST_HOST_LADSPA 0)
set(LIGHTHOST_LINUX_AUDIO 0)
if(UNIX AND NOT APPLE)
    set(LIGHTHOST_HOST_LV2 1)
    set(LIGHTHOST_LINUX_AUDIO 1)   # ALSA + JACK exist only on Linux
endif()

set(LIGHTHOST_HOST_AU 0)
if(APPLE)
    set(LIGHTHOST_HOST_AU 1)
endif()

set(LIGHTHOST_ASIO 0)
if(WIN32 AND LIGHTHOST_ASIO_SDK)
    set(LIGHTHOST_ASIO 1)
    target_include_directories(LightHost PRIVATE "${LIGHTHOST_ASIO_SDK}/common")
endif()

target_compile_definitions(LightHost PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:LightHost,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:LightHost,JUCE_VERSION>"
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=${LIGHTHOST_HOST_VST2}
    JUCE_PLUGINHOST_LV2=${LIGHTHOST_HOST_LV2}
    JUCE_PLUGINHOST_LADSPA=${LIGHTHOST_HOST_LADSPA}
    JUCE_PLUGINHOST_AU=${LIGHTHOST_HOST_AU}
    JUCE_ASIO=${LIGHTHOST_ASIO}
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=1
    JUCE_ALSA=${LIGHTHOST_LINUX_AUDIO}
    JUCE_JACK=${LIGHTHOST_LINUX_AUDIO}
    JUCE_USE_FLAC=0
    JUCE_USE_OGGVORBIS=0
    JUCE_USE_MP3AUDIOFORMAT=0
    JUCE_USE_LAME_AUDIO_FORMAT=0
    JUCE_USE_WINDOWS_MEDIA_FORMAT=0)

juce_add_binary_data(LightHostData SOURCES
    Resources/icon.png
    Resources/fonts/Inter-Regular.ttf
    Resources/fonts/Inter-SemiBold.ttf)

target_link_libraries(LightHost
    PRIVATE
        LightHostData
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_audio_devices
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Tests (optional): test plugins, tools and the registered ctest tests, see tests/README.md
# ---------------------------------------------------------------------------
option(LIGHTHOST_BUILD_TESTS "Build the tests (Linux: they also need jackd, Xvfb and python3 with numpy and JACK-Client)" OFF)

if(LIGHTHOST_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
