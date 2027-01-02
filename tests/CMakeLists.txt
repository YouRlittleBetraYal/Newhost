# Tests for Light Host. Enabled with -DLIGHTHOST_BUILD_TESTS=ON (see tests/README.md).
#
#   cmake --build build --target LHTests     builds the test plugins and tools
#   ctest --test-dir build --output-on-failure

# --- Test plugins (VST3). They are built into the build tree only; nothing is installed. -------------
function(lht_add_plugin target productName code)
    juce_add_plugin(${target}
        COMPANY_NAME "LHTest" PLUGIN_MANUFACTURER_CODE Lhts PLUGIN_CODE ${code}
        FORMATS VST3 PRODUCT_NAME "${productName}"
        COPY_PLUGIN_AFTER_BUILD FALSE)
    target_compile_definitions(${target} PUBLIC
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 ${ARGN})
    target_link_libraries(${target} PRIVATE juce::juce_audio_utils)
endfunction()

lht_add_plugin(TestTone   "Test Tone"   Tone)
target_sources(TestTone PRIVATE plugins/Tone.cpp)

# NULLFX_MODE: 0 = stereo pass-through, 1 = mono or stereo pass-through, 2 = mono or stereo, gain 0.5
lht_add_plugin(NullStereo "Null Stereo" Lhn1 NULLFX_MODE=0 "NULLFX_NAME=\"Null Stereo\"")
lht_add_plugin(NullMono   "Null Mono"   Lhn2 NULLFX_MODE=1 "NULLFX_NAME=\"Null Mono\"")
lht_add_plugin(GainMono   "Gain Mono"   Lhn3 NULLFX_MODE=2 "NULLFX_NAME=\"Gain Mono\"")
target_sources(NullStereo PRIVATE plugins/Null.cpp)
target_sources(NullMono   PRIVATE plugins/Null.cpp)
target_sources(GainMono   PRIVATE plugins/Null.cpp)

# --- Tools ------------------------------------------------------------------------------------------
juce_add_console_app(LHScan)
target_sources(LHScan PRIVATE tools/LHScan.cpp)
target_compile_definitions(LHScan PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(LHScan PRIVATE juce::juce_audio_processors juce::juce_audio_utils)

juce_add_console_app(BridgeTest)
target_sources(BridgeTest PRIVATE bridge/BridgeTest.cpp)
target_include_directories(BridgeTest PRIVATE bridge ${PROJECT_SOURCE_DIR}/Source)
target_compile_definitions(BridgeTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(BridgeTest PRIVATE
    juce::juce_audio_devices juce::juce_audio_basics juce::juce_recommended_config_flags)

add_custom_target(LHTests DEPENDS
    TestTone_VST3 NullStereo_VST3 NullMono_VST3 GainMono_VST3 LHScan BridgeTest LightHost)

# --- Registered tests ---------------------------------------------------------------------------------
add_test(NAME bridge COMMAND BridgeTest check)
set_tests_properties(bridge PROPERTIES TIMEOUT 300)

if(UNIX AND NOT APPLE)
    find_package(Python3 COMPONENTS Interpreter)

    if(Python3_FOUND)
        add_test(NAME engine
                 COMMAND ${Python3_EXECUTABLE} -m unittest discover -v -s ${CMAKE_CURRENT_SOURCE_DIR} -p "test_*.py")
        set_tests_properties(engine PROPERTIES
            TIMEOUT 1500
            ENVIRONMENT "LIGHTHOST_BIN=$<TARGET_FILE:LightHost>;LIGHTHOST_BUILD_DIR=${CMAKE_BINARY_DIR}")
    else()
        message(WARNING "Python 3 not found: the 'engine' tests are not registered")
    endif()
endif()
