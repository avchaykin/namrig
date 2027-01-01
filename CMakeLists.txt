cmake_minimum_required(VERSION 3.22)

set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")
project(NamRig VERSION 1.1.1 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(MSVC)
    # One .exe that needs no "Visual C++ Redistributable".
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8 /bigobj)
    add_compile_definitions(NOMINMAX _USE_MATH_DEFINES)
endif()

option(NAMRIG_TSAN "Build with ThreadSanitizer" OFF)
option(NAMRIG_ASAN "Build with AddressSanitizer + UBSan" OFF)
if(NAMRIG_TSAN)
    add_compile_options(-fsanitize=thread -g)
    add_link_options(-fsanitize=thread)
elseif(NAMRIG_ASAN)
    add_compile_options(-fsanitize=address,undefined -g)
    add_link_options(-fsanitize=address,undefined)
endif()

# --- Dependencies -----------------------------------------------------------
# Point FETCHCONTENT_SOURCE_DIR_JUCE / FETCHCONTENT_SOURCE_DIR_NAMCORE at local
# checkouts to build offline.
include(FetchContent)

FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 9.0.7
    GIT_SHALLOW TRUE)

# Only the sources are wanted, not NAM's own tools, so SOURCE_SUBDIR names a
# folder without a CMakeLists.txt.
FetchContent_Declare(namcore
    GIT_REPOSITORY https://github.com/sdatkinson/NeuralAmpModelerCore.git
    GIT_TAG v0.6.2
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR NAM)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)       # about the dates of unpacked files
endif()

# Makes the MP3 files. Two places with the same file; only its sources are used, as above.
FetchContent_Declare(lame
    URL https://downloads.sourceforge.net/project/lame/lame/3.100/lame-3.100.tar.gz
        http://deb.debian.org/debian/pool/main/l/lame/lame_3.100.orig.tar.gz
    URL_HASH SHA256=ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e
    SOURCE_SUBDIR libmp3lame)

FetchContent_MakeAvailable(juce namcore lame)

# --- NAM core ---------------------------------------------------------------
# An OBJECT library, not a static one: NAM registers its architectures from
# static initialisers, which a linker would drop from an archive.
file(GLOB_RECURSE NAM_SOURCES CONFIGURE_DEPENDS "${namcore_SOURCE_DIR}/NAM/*.cpp")
add_library(namcore_objs OBJECT ${NAM_SOURCES})
target_include_directories(namcore_objs SYSTEM PUBLIC
    "${namcore_SOURCE_DIR}"
    "${namcore_SOURCE_DIR}/Dependencies/eigen"
    "${namcore_SOURCE_DIR}/Dependencies/nlohmann"
    "${namcore_SOURCE_DIR}/Dependencies/AudioDSPTools")
target_compile_definitions(namcore_objs PUBLIC NAM_SAMPLE_FLOAT NAM_ENABLE_A2_FAST)
# Real-time DSP: keep it optimised even in Debug builds.
if(MSVC)
    target_compile_options(namcore_objs PRIVATE /w)
else()
    target_compile_options(namcore_objs PRIVATE -w -O3)
endif()
# Damaged model files must raise an error instead of undefined behaviour.
if(MSVC)
    target_compile_options(namcore_objs PUBLIC "/FI${CMAKE_CURRENT_SOURCE_DIR}/Source/NamJsonAssert.h")
else()
    target_compile_options(namcore_objs PUBLIC
        "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/Source/NamJsonAssert.h\"")
endif()

# --- LAME -------------------------------------------------------------------
file(GLOB LAME_SOURCES CONFIGURE_DEPENDS "${lame_SOURCE_DIR}/libmp3lame/*.c")
add_library(mp3lame STATIC ${LAME_SOURCES})
target_include_directories(mp3lame SYSTEM PUBLIC "${lame_SOURCE_DIR}/include")
target_include_directories(mp3lame PRIVATE Libraries/lame "${lame_SOURCE_DIR}/libmp3lame" "${lame_SOURCE_DIR}/mpglib")
target_compile_definitions(mp3lame PRIVATE HAVE_CONFIG_H)
if(MSVC)
    target_compile_options(mp3lame PRIVATE /w)
    target_compile_definitions(mp3lame PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(mp3lame PRIVATE -w -O3)
endif()

# --- Engine (shared by app and tests) ---------------------------------------
set(ENGINE_SOURCES
    Source/Engine.cpp
    Source/Processors.cpp
    Source/NamProcessor.cpp
    Source/PluginHost.cpp
    Source/Recorder.cpp
    Source/Looper.cpp
    Source/Midi.cpp
    Source/Spectrum.cpp
    Source/Player.cpp
    Source/DeviceOut.cpp
    Source/Library.cpp)

set(COMMON_DEFS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_MP3AUDIOFORMAT=1      # to play recordings
    JUCE_MODAL_LOOPS_PERMITTED=0)
if(WIN32)
    # ASIO gives the lowest latency. JUCE brings the header it needs.
    list(APPEND COMMON_DEFS JUCE_ASIO=1)
endif()

set(COMMON_LIBS
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# --- App --------------------------------------------------------------------
juce_add_gui_app(NamRig
    PRODUCT_NAME "NamRig"
    BUNDLE_ID "local.namrig.app"
    COMPANY_NAME "NamRig"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Assets/icon/icon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "NamRig processes the guitar signal from your audio input."
    PLUGINHOST_AU TRUE
    DOCUMENT_EXTENSIONS namrig
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE)

target_sources(NamRig PRIVATE
    ${ENGINE_SOURCES}
    Source/Main.cpp
    Source/AudioHost.cpp
    Source/MainComponent.cpp
    Source/Canvas.cpp
    Source/NodeView.cpp
    Source/Displays.cpp
    Source/Sidebar.cpp
    Source/Theme.cpp)
target_compile_definitions(NamRig PRIVATE ${COMMON_DEFS}
    JUCE_APPLICATION_NAME_STRING="NamRig"
    JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}")
juce_add_binary_data(NamRigAssets SOURCES
    Assets/fonts/GeistMono-Regular.ttf
    Assets/fonts/GeistMono-Bold.ttf)
target_link_libraries(NamRig PRIVATE namcore_objs mp3lame NamRigAssets ${COMMON_LIBS})

# --- Tests ------------------------------------------------------------------
juce_add_console_app(NamRigTests PRODUCT_NAME "NamRigTests" PLUGINHOST_AU TRUE)
target_sources(NamRigTests PRIVATE ${ENGINE_SOURCES} Tests/Tests.cpp)
target_include_directories(NamRigTests PRIVATE Source)
target_compile_definitions(NamRigTests PRIVATE ${COMMON_DEFS}
    NAM_EXAMPLE_MODELS="${namcore_SOURCE_DIR}/example_models")
target_link_libraries(NamRigTests PRIVATE namcore_objs mp3lame ${COMMON_LIBS})

enable_testing()
foreach(suite IN ITEMS nam routing state drift fuzz library recorder looper tracks player plugins midi)
    add_test(NAME ${suite} COMMAND NamRigTests ${suite})
endforeach()

# Blocks must stay under the mouse while they are dragged.
add_test(NAME drag COMMAND NamRig --drag-test --data "${CMAKE_CURRENT_BINARY_DIR}/drag-test")
