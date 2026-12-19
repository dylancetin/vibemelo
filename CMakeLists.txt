cmake_minimum_required(VERSION 3.22)

# macOS: universal binary, 11.0+ (must be set before project()).
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
endif()

project(VibeMelo VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(VIBEMELO_BUILD_TESTS "Build unit tests" ON)
set(VIBEMELO_JUCE_DIR "" CACHE PATH "Path to a local JUCE 8 checkout (otherwise fetched from GitHub)")

if(VIBEMELO_JUCE_DIR)
    add_subdirectory("${VIBEMELO_JUCE_DIR}" juce EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.12 GIT_SHALLOW ON)
    FetchContent_MakeAvailable(JUCE)
endif()

if(MSVC)
    set(VM_WARNINGS /W4)
else()
    set(VM_WARNINGS -Wall -Wextra -Wno-unused-parameter)
endif()

# ---- vm_core: model, analysis, DSP, edit operations. Plain C++20, NO JUCE. ---------------------
file(GLOB_RECURSE VM_CORE_SOURCES CONFIGURE_DEPENDS Source/Core/*.cpp Source/Core/*.h)
add_library(vm_core STATIC ${VM_CORE_SOURCES})
target_include_directories(vm_core PUBLIC Source)
target_compile_options(vm_core PRIVATE ${VM_WARNINGS})
if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(vm_core PUBLIC Threads::Threads)
endif()

# ---- JUCE-side sources ---------------------------------------------------------------------------
file(GLOB_RECURSE VM_ENGINE_SOURCES CONFIGURE_DEPENDS Source/Engine/*.cpp Source/Engine/*.h)
file(GLOB_RECURSE VM_UI_SOURCES     CONFIGURE_DEPENDS Source/UI/*.cpp Source/UI/*.h)
if(APPLE)
    # Objective-C++ for what only AppKit can tell (e.g. Source/UI/Shell/NativeFocusMac.mm)
    file(GLOB_RECURSE VM_UI_MAC_SOURCES CONFIGURE_DEPENDS Source/UI/*.mm)
    list(APPEND VM_UI_SOURCES ${VM_UI_MAC_SOURCES})
endif()
file(GLOB_RECURSE VM_PLUGIN_SOURCES CONFIGURE_DEPENDS Source/Plugin/*.cpp Source/Plugin/*.h)
file(GLOB_RECURSE VM_CLI_SOURCES    CONFIGURE_DEPENDS Source/CLI/*.cpp Source/CLI/*.h)

set(VM_JUCE_DEFS
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_REPORT_APP_USAGE=0 JUCE_MODAL_LOOPS_PERMITTED=0 JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_USE_MP3AUDIOFORMAT=1) # MP3 import on Linux / Windows (JUCE's own decoder; macOS also reads it through CoreAudio)
set(VM_ENGINE_JUCE_LIBS juce::juce_core juce::juce_events juce::juce_data_structures
    juce::juce_audio_basics juce::juce_audio_formats)

set(VM_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND VM_FORMATS AU)
endif()

juce_add_plugin(VibeMelo
    PRODUCT_NAME "VibeMelo"
    COMPANY_NAME "VibeMelo"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Logo/vibemelo-app-icon-1024.png"
    BUNDLE_ID "com.vibemelo.VibeMelo"
    PLUGIN_MANUFACTURER_CODE Vbml
    PLUGIN_CODE Vmel
    FORMATS ${VM_FORMATS}
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "VibeMelo records audio you want to edit."
    DOCUMENT_EXTENSIONS vibemelo # the standalone app opens project files (Finder association via the bundle's Info.plist)
    VST3_CATEGORIES Fx "Pitch Shift"
    AU_MAIN_TYPE kAudioUnitType_Effect)

target_sources(VibeMelo PRIVATE ${VM_ENGINE_SOURCES} ${VM_UI_SOURCES} ${VM_PLUGIN_SOURCES})
# JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP: the standalone is our own application (Source/Standalone), not JUCE's default wrapper.
target_compile_definitions(VibeMelo PUBLIC ${VM_JUCE_DEFS} JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1)
target_compile_options(VibeMelo PRIVATE ${VM_WARNINGS})
target_link_libraries(VibeMelo
    PRIVATE vm_core ${VM_ENGINE_JUCE_LIBS} juce::juce_audio_utils juce::juce_audio_devices
            juce::juce_audio_processors juce::juce_gui_basics juce::juce_gui_extra juce::juce_graphics
    PUBLIC  juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

# The standalone application: compiled into the Standalone target only (not into the plugin formats).
file(GLOB_RECURSE VM_STANDALONE_SOURCES CONFIGURE_DEPENDS Source/Standalone/*.cpp Source/Standalone/*.h)
target_sources(VibeMelo_Standalone PRIVATE ${VM_STANDALONE_SOURCES})
target_compile_options(VibeMelo_Standalone PRIVATE ${VM_WARNINGS})

# ---- vibemelo-cli: headless analyse / edit / render, for scripting and end-to-end checks ---------
juce_add_console_app(vibemelo-cli PRODUCT_NAME "vibemelo-cli")
target_sources(vibemelo-cli PRIVATE ${VM_ENGINE_SOURCES} ${VM_CLI_SOURCES})
target_compile_definitions(vibemelo-cli PRIVATE ${VM_JUCE_DEFS})
target_compile_options(vibemelo-cli PRIVATE ${VM_WARNINGS})
target_link_libraries(vibemelo-cli PRIVATE vm_core ${VM_ENGINE_JUCE_LIBS} juce::juce_recommended_config_flags)

# ---- tests ---------------------------------------------------------------------------------------
# Tests/Core/<Area>/*.cpp  -> executable vm_test_<area> (no JUCE)
# Tests/Engine/*.cpp       -> executable vm_test_engine (JUCE console app with Source/Engine)
if(VIBEMELO_BUILD_TESTS)
    enable_testing()
    file(GLOB VM_TEST_AREAS CONFIGURE_DEPENDS LIST_DIRECTORIES true Tests/Core/*)
    foreach(area_dir ${VM_TEST_AREAS})
        if(IS_DIRECTORY "${area_dir}")
            get_filename_component(area "${area_dir}" NAME)
            string(TOLOWER "${area}" area_lc)
            file(GLOB_RECURSE area_sources CONFIGURE_DEPENDS "${area_dir}/*.cpp")
            if(area_sources)
                add_executable(vm_test_${area_lc} ${area_sources} Tests/TestMain.cpp)
                target_include_directories(vm_test_${area_lc} PRIVATE Tests)
                target_link_libraries(vm_test_${area_lc} PRIVATE vm_core)
                add_test(NAME ${area_lc} COMMAND vm_test_${area_lc})
            endif()
        endif()
    endforeach()

    file(GLOB_RECURSE VM_ENGINE_TEST_SOURCES CONFIGURE_DEPENDS Tests/Engine/*.cpp)
    if(VM_ENGINE_TEST_SOURCES)
        juce_add_console_app(vm_test_engine PRODUCT_NAME "vm_test_engine")
        # The processor is tested too, without GUI: PluginEditorFactory.cpp (createEditor) stays out, the tests stub it.
        target_sources(vm_test_engine PRIVATE ${VM_ENGINE_SOURCES} ${VM_ENGINE_TEST_SOURCES} Tests/TestMain.cpp
            Source/Plugin/PluginProcessor.cpp Source/Plugin/PluginProcessor.h)
        target_include_directories(vm_test_engine PRIVATE Tests)
        target_compile_definitions(vm_test_engine PRIVATE ${VM_JUCE_DEFS})
        target_link_libraries(vm_test_engine PRIVATE vm_core ${VM_ENGINE_JUCE_LIBS} juce::juce_audio_processors_headless
            juce::juce_recommended_config_flags)
        add_test(NAME engine COMMAND vm_test_engine)
    endif()

    # Tests/UI/*.cpp -> vm_test_ui: logic of the UI that runs without a window (key routing, editor size)
    file(GLOB_RECURSE VM_UI_TEST_SOURCES CONFIGURE_DEPENDS Tests/UI/*.cpp)
    if(VM_UI_TEST_SOURCES)
        juce_add_console_app(vm_test_ui PRODUCT_NAME "vm_test_ui")
        target_sources(vm_test_ui PRIVATE ${VM_UI_TEST_SOURCES} Tests/TestMain.cpp
            Source/UI/Shell/CommandInfo.cpp Source/UI/Shell/EditorSize.cpp Source/UI/Shell/KeyRouting.cpp Source/UI/Shell/KeyFocusLog.cpp Source/UI/Shell/NativeFocusOther.cpp)
        if(APPLE)
            target_sources(vm_test_ui PRIVATE Source/UI/Shell/NativeFocusMac.mm)
        endif()
        target_include_directories(vm_test_ui PRIVATE Tests)
        target_compile_definitions(vm_test_ui PRIVATE ${VM_JUCE_DEFS})
        target_compile_options(vm_test_ui PRIVATE ${VM_WARNINGS})
        target_link_libraries(vm_test_ui PRIVATE vm_core ${VM_ENGINE_JUCE_LIBS} juce::juce_gui_basics juce::juce_recommended_config_flags)
        add_test(NAME ui COMMAND vm_test_ui)
    endif()
endif()
