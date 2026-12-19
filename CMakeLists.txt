# LiveLily: its core (the engine, the editor, the views), the desktop app (with JUCE), and the headless runner, which runs the tests with no window
#   cmake -B build && cmake --build build && ctest --test-dir build
# (with -DLIVELILY_JUCE_DIR=path to build with a JUCE checkout instead of fetching JUCE, and -DLIVELILY_PYO=OFF to build without Python)
# the programs are built into bin/, from where they find LiveLily's resources in ../resources (see src/paths.h)
# included by another project (e.g. LiveLily-part, with FetchContent or add_subdirectory), it builds only its libraries:
# livelily_core, livelily_platform_juce and livelily_juce_canvas (set LIVELILY_PYO to OFF before, for no Python)

cmake_minimum_required(VERSION 3.20)
project(LiveLily LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release)
endif()

option(LIVELILY_PYO "Build with Python and pyo (needs Python's development files, and pyo installed in that Python)" ON)
# the programs (the desktop app and the headless runner) and the tests, when LiveLily is built by itself, not included by another project
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
	set(livelily_top_level ON)
else()
	set(livelily_top_level OFF)
endif()
option(LIVELILY_BUILD_PROGRAMS "Build the desktop app, the headless runner and the tests" ${livelily_top_level})

# FluidSynth, for SoundFonts (\instname.sndfont): with pkg-config (Linux, macOS), as a CMake package (e.g. vcpkg on Windows)
# or as a library file of its own
# pkg-config can find FluidSynth and still give neither its flags nor its libraries, when a package it requires isn't in pkg-config's
# path (e.g. Homebrew's readline on macOS), so its answer counts only if it gives the libraries
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
	pkg_check_modules(FLUIDSYNTH IMPORTED_TARGET fluidsynth)
endif()
if(TARGET PkgConfig::FLUIDSYNTH AND FLUIDSYNTH_LINK_LIBRARIES)
	set(fluidsynth_target PkgConfig::FLUIDSYNTH)
	set(fluidsynth_found "pkg-config (${FLUIDSYNTH_LINK_LIBRARIES})")
else()
	find_package(FluidSynth CONFIG QUIET)
	if(TARGET FluidSynth::libfluidsynth)
		set(fluidsynth_target FluidSynth::libfluidsynth)
		set(fluidsynth_found "its CMake package (${FluidSynth_DIR})")
	else()
		find_library(LIVELILY_FLUIDSYNTH_LIBRARY NAMES fluidsynth libfluidsynth HINTS ${FLUIDSYNTH_LIBDIR})
		if(NOT LIVELILY_FLUIDSYNTH_LIBRARY)
			message(FATAL_ERROR "FluidSynth wasn't found: install it (e.g. libfluidsynth-dev, Homebrew's fluid-synth, or vcpkg's fluidsynth)")
		endif()
		set(fluidsynth_target "${LIVELILY_FLUIDSYNTH_LIBRARY}")
		set(fluidsynth_found "its library (${LIVELILY_FLUIDSYNTH_LIBRARY})")
	endif()
endif()
# the directory of fluidsynth.h, which none of these ways always gives (e.g. the pkg-config of Homebrew above, or FluidSynth's CMake
# package), so it is looked for too, from pkg-config's includedir and next to the package (lib/cmake/fluidsynth -> include)
find_path(LIVELILY_FLUIDSYNTH_INCLUDE_DIR fluidsynth.h HINTS ${FLUIDSYNTH_INCLUDEDIR} ${FLUIDSYNTH_INCLUDE_DIRS} "${FluidSynth_DIR}/../../../include")
if(NOT LIVELILY_FLUIDSYNTH_INCLUDE_DIR)
	message(FATAL_ERROR "FluidSynth was found with ${fluidsynth_found}, but not fluidsynth.h: give its directory with -DLIVELILY_FLUIDSYNTH_INCLUDE_DIR=...")
endif()
message(STATUS "FluidSynth: found with ${fluidsynth_found}, and fluidsynth.h in ${LIVELILY_FLUIDSYNTH_INCLUDE_DIR}")
add_library(livelily_fluidsynth INTERFACE)
target_link_libraries(livelily_fluidsynth INTERFACE ${fluidsynth_target})
target_include_directories(livelily_fluidsynth INTERFACE "${LIVELILY_FLUIDSYNTH_INCLUDE_DIR}")
set(LIVELILY_FLUIDSYNTH livelily_fluidsynth)

# Python, embedded to run pyo
if(LIVELILY_PYO)
	find_package(Python3 COMPONENTS Interpreter Development.Embed REQUIRED)
endif()

# JUCE, for the platform (MIDI and audio devices, see platform/), from a directory given (e.g. a JUCE checkout), or fetched at a fixed version
# (AGPLv3, see the migration plan); its helper juceaide is built when CMake configures
set(LIVELILY_JUCE_DIR "" CACHE PATH "A directory with JUCE to build with, instead of fetching JUCE")
# (unless the project that includes LiveLily has added JUCE already)
if(TARGET juce::juce_core)
	message(STATUS "JUCE: added by the project that includes LiveLily")
elseif(LIVELILY_JUCE_DIR)
	add_subdirectory("${LIVELILY_JUCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)
else()
	include(FetchContent)
	FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.12 GIT_SHALLOW TRUE)
	FetchContent_MakeAvailable(juce)
endif()

# the platform of LiveLily with JUCE: MIDI output (in-house on Linux) and audio devices, compiled into every program that links it, with the JUCE modules it needs
add_library(livelily_platform_juce INTERFACE)
target_sources(livelily_platform_juce INTERFACE "${PROJECT_SOURCE_DIR}/platform/juce_audio.cpp" "${PROJECT_SOURCE_DIR}/platform/juce_platform.cpp")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	# MIDI with the ALSA sequencer, as JUCE's MIDI sends nothing with kernels whose sequencer has no MIDI 2.0 (see alsa_midi.cpp)
	find_package(ALSA REQUIRED)
	target_sources(livelily_platform_juce INTERFACE "${PROJECT_SOURCE_DIR}/platform/alsa_midi.cpp")
	target_link_libraries(livelily_platform_juce INTERFACE ALSA::ALSA)
else()
	target_sources(livelily_platform_juce INTERFACE "${PROJECT_SOURCE_DIR}/platform/juce_midi.cpp")
endif()
target_include_directories(livelily_platform_juce INTERFACE "${PROJECT_SOURCE_DIR}/platform")
target_link_libraries(livelily_platform_juce INTERFACE juce::juce_audio_devices juce::juce_recommended_config_flags)
# the platform runs JUCE's message loop for a moment to find the MIDI ports (see platform.h), which needs modal loops
target_compile_definitions(livelily_platform_juce INTERFACE
	JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 JUCE_STANDALONE_APPLICATION=1 JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_DISPLAY_SPLASH_SCREEN=0
	JUCE_MODAL_LOOPS_PERMITTED=1)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	# JACK, besides ALSA: JUCE loads the JACK library when the program runs, and needs only its headers to build
	target_compile_definitions(livelily_platform_juce INTERFACE JUCE_JACK=1)
endif()

# the core: the engine (session, parser, sequencer, instruments), the editor, its grids, and the keys
set(LIVELILY_CORE_SOURCES
	src/canvas.cpp src/cellgrid.cpp src/clock.cpp src/grid_painter.cpp src/limiter.cpp src/codetext.cpp src/editor.cpp src/function.cpp src/instrument.cpp src/keys.cpp src/midifile.cpp src/musicxml.cpp src/osc.cpp src/osc_packet.cpp src/osc_udp.cpp src/recorder.cpp
	src/parser.cpp src/paths.cpp src/score.cpp src/score_export.cpp src/score_view.cpp src/sequencer.cpp src/session.cpp src/session_dump.cpp src/session_setup.cpp src/soundfont.cpp
	src/note_detector.cpp src/serial_port.cpp src/system_command.cpp src/test_midi.cpp src/test_run.cpp src/udp.cpp src/views.cpp src/app.cpp src/workspace.cpp src/workspace_alignment.cpp src/workspace_editors.cpp src/workspace_keys.cpp src/workspace_shell.cpp src/terminal.cpp)
if(LIVELILY_PYO)
	list(APPEND LIVELILY_CORE_SOURCES src/PyoClass.cpp src/pyo_classes.cpp)
endif()
add_library(livelily_core STATIC ${LIVELILY_CORE_SOURCES})
target_include_directories(livelily_core PUBLIC src)
find_package(Threads REQUIRED)
# zlib, for compressed MusicXML files (.mxl, see musicxml.cpp), which the editor loads
find_package(ZLIB REQUIRED)
target_link_libraries(livelily_core PUBLIC ${LIVELILY_FLUIDSYNTH} Threads::Threads ZLIB::ZLIB)
if(LIVELILY_PYO)
	target_compile_definitions(livelily_core PUBLIC USEPYO)
	target_link_libraries(livelily_core PUBLIC Python3::Python)
endif()
# the terminal panes (:vert term, :horz term, see terminal.h): a pseudo-terminal (forkpty(), in libutil on Linux, and ConPTY on Windows)
# and libvterm, which keeps the screen of the terminal, fetched (or from a checkout, with -DLIVELILY_VTERM_DIR) and compiled here
# as it has no CMake project of its own (its generated tables are in its repository, so it needs nothing else to build)
set(LIVELILY_VTERM_DIR "" CACHE PATH "A directory with libvterm to build with, instead of fetching libvterm")
if(LIVELILY_VTERM_DIR)
	set(livelily_vterm_source "${LIVELILY_VTERM_DIR}")
else()
	include(FetchContent)
	FetchContent_Declare(livelily_libvterm GIT_REPOSITORY https://github.com/neovim/libvterm.git GIT_TAG 934bc2fbf21800ac3458a499df8820ca5fb45fd3)
	FetchContent_MakeAvailable(livelily_libvterm)
	set(livelily_vterm_source "${livelily_libvterm_SOURCE_DIR}")
endif()
add_library(livelily_vterm STATIC
	"${livelily_vterm_source}/src/encoding.c" "${livelily_vterm_source}/src/keyboard.c" "${livelily_vterm_source}/src/mouse.c"
	"${livelily_vterm_source}/src/parser.c" "${livelily_vterm_source}/src/pen.c" "${livelily_vterm_source}/src/screen.c"
	"${livelily_vterm_source}/src/state.c" "${livelily_vterm_source}/src/unicode.c" "${livelily_vterm_source}/src/vterm.c")
target_include_directories(livelily_vterm PUBLIC "${livelily_vterm_source}/include" PRIVATE "${livelily_vterm_source}/src")
set_target_properties(livelily_vterm PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
if(MSVC)
	# libvterm is C written for GCC and Clang, which MSVC compiles with warnings that are not LiveLily's to fix
	target_compile_options(livelily_vterm PRIVATE /W0)
	target_compile_definitions(livelily_vterm PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
target_link_libraries(livelily_core PUBLIC livelily_vterm)
target_compile_definitions(livelily_core PRIVATE LIVELILY_TERMINAL)
if(UNIX AND NOT APPLE)
	target_link_libraries(livelily_core PUBLIC util)
endif()
if(WIN32)
	# the Documents folder (SHGetKnownFolderPath(), see paths.cpp), and Winsock for OSC (see udp.cpp)
	target_link_libraries(livelily_core PUBLIC shell32 ole32 ws2_32)
endif()
if(MSVC)
	target_compile_options(livelily_core PRIVATE /W3 /utf-8)
	target_compile_definitions(livelily_core PUBLIC _USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
	target_compile_options(livelily_core PRIVATE -Wall -Werror=return-type)
endif()

# the canvas of the views with JUCE (see desktop/juce_canvas.h), for the desktop app and LiveLily-part, compiled into every program
# that links it, as the platform is, with the JUCE module it needs (the program links livelily_platform_juce too, for JUCE's settings)
add_library(livelily_juce_canvas INTERFACE)
target_sources(livelily_juce_canvas INTERFACE "${PROJECT_SOURCE_DIR}/desktop/juce_canvas.cpp")
target_include_directories(livelily_juce_canvas INTERFACE "${PROJECT_SOURCE_DIR}/desktop")
target_link_libraries(livelily_juce_canvas INTERFACE livelily_core juce::juce_gui_basics)

if(NOT LIVELILY_BUILD_PROGRAMS)
	return()
endif()

# the desktop app, bin/livelily (see desktop/ and doc/stage4_inventory.md, step 8): a window with LiveLily in it, drawn with JUCE
# on macOS an app bundle, bin/livelily.app (named after the program), with the resources in it (in Contents/Resources, see src/paths.h)
juce_add_gui_app(livelily_desktop PRODUCT_NAME "LiveLily" COMPANY_NAME "LiveLily" VERSION 0.2)
target_sources(livelily_desktop PRIVATE desktop/main.cpp desktop/main_component.cpp desktop/x11_keys.cpp)
target_include_directories(livelily_desktop PRIVATE desktop)
# the file dialogs wait for the choice of the user (see MainComponent::chooseFileToSave()), with modal loops (see livelily_platform_juce)
target_link_libraries(livelily_desktop PRIVATE livelily_core livelily_platform_juce livelily_juce_canvas juce::juce_recommended_config_flags)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	# X, asked whether Alt is held (see desktop/x11_keys.h)
	find_package(X11 REQUIRED)
	target_link_libraries(livelily_desktop PRIVATE X11::X11)
endif()
# into bin/, from where it finds LiveLily's resources in ../resources (see src/paths.h), as the other programs
set_target_properties(livelily_desktop PROPERTIES OUTPUT_NAME livelily RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin")
foreach(config ${CMAKE_CONFIGURATION_TYPES})
	string(TOUPPER ${config} CONFIG)
	set_target_properties(livelily_desktop PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${CONFIG} "${PROJECT_SOURCE_DIR}/bin")
endforeach()
if(APPLE)
	add_custom_command(TARGET livelily_desktop POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/resources" "$<TARGET_BUNDLE_CONTENT_DIR:livelily_desktop>/Resources")
endif()

# the headless runner
add_executable(livelily_headless headless/main.cpp headless/platform.cpp)
target_link_libraries(livelily_headless PRIVATE livelily_core livelily_platform_juce)
set_target_properties(livelily_headless PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin")
foreach(config ${CMAKE_CONFIGURATION_TYPES})
	string(TOUPPER ${config} CONFIG)
	set_target_properties(livelily_headless PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${CONFIG} "${PROJECT_SOURCE_DIR}/bin")
endforeach()

# the tests: every test file (tests/private/lyv/*.lyv) with a snapshot in tests/private/snapshots runs in the headless runner
# (the test files are kept out of the published repository, so there the tests are only built and none runs)
# and its dump is compared with the snapshot up to the sections of the editor (see tests/compare.cmake)
# the snapshots are made by the app's test mode (tests/snapshots.sh save), which also checks the editor's sections and the screen
enable_testing()
# OSC: packets, and messages through a socket (with no test files, so it runs everywhere)
add_executable(livelily_osc_test tests/osc_test.cpp)
target_link_libraries(livelily_osc_test PRIVATE livelily_core)
add_test(NAME osc COMMAND livelily_osc_test)
file(GLOB LIVELILY_TEST_FILES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/private/lyv/*.lyv")
foreach(test_file ${LIVELILY_TEST_FILES})
	get_filename_component(test_name "${test_file}" NAME_WE)
	set(snapshot "${PROJECT_SOURCE_DIR}/tests/private/snapshots/${test_name}.dump")
	if(NOT EXISTS "${snapshot}")
		continue()
	endif()
	add_test(NAME ${test_name} COMMAND ${CMAKE_COMMAND}
		-DRUNNER=$<TARGET_FILE:livelily_headless> -DLYV=${test_file} -DSNAPSHOT=${snapshot}
		-DOUT=${CMAKE_BINARY_DIR}/dumps/${test_name}.dump -DPYO=${LIVELILY_PYO} -P ${PROJECT_SOURCE_DIR}/tests/compare.cmake)
	set_tests_properties(${test_name} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/dumps")
