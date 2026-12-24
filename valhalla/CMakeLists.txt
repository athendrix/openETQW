# SPDX-License-Identifier: GPL-3.0-or-later
#
# openETQW as a Valhalla ROM: the engine and the game module linked into one
# WebAssembly module. Configure through valhalla/build.sh, which sets:
#   OPENETQW_GAME_REPO  the openETQW-game checkout
#   VALHALLA_SDK_C      Valhalla's guest/sdk-c
#   ZLIB_SOURCE         zlib's source tree
#   GL_HEADERS          a folder with GL/gl.h and KHR/khrplatform.h (constants only)
#   VULKAN_HEADERS      a folder with vulkan/vulkan.h and vk_video (types only)
cmake_minimum_required( VERSION 3.20 )
project( openETQW-valhalla LANGUAGES C CXX )

set( CMAKE_CXX_STANDARD 17 )
set( CMAKE_CXX_EXTENSIONS ON )
set( CMAKE_C_STANDARD 11 )
get_filename_component( ENGINE "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE )
find_package( Python3 REQUIRED COMPONENTS Interpreter )

foreach( var OPENETQW_GAME_REPO VALHALLA_SDK_C ZLIB_SOURCE GL_HEADERS VULKAN_HEADERS )
	if( NOT ${var} )
		message( FATAL_ERROR "${var} is not set (use valhalla/build.sh)" )
	endif()
endforeach()
set( GAME "${OPENETQW_GAME_REPO}" )

# the game headers the engine compiles against, as the desktop builds stage them
execute_process(
	COMMAND ${Python3_EXECUTABLE} ${ENGINE}/tools/build/stage_game.py ${ENGINE} ${GAME} ${ENGINE}/.tmp/gamelibs_stage
	OUTPUT_VARIABLE STAGE OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY )
execute_process(
	COMMAND ${Python3_EXECUTABLE} ${ENGINE}/tools/build/openetqw_version.py --header-out ${CMAKE_CURRENT_BINARY_DIR}/openetqw_version_generated.h
	WORKING_DIRECTORY ${ENGINE} OUTPUT_QUIET )

# Exceptions: id's error handling throws (idException, idCommon::Error). Valhalla takes
# the exnref model only.
set( WASM_FLAGS -fwasm-exceptions "SHELL:-mllvm -wasm-use-legacy-eh=false" )
add_compile_options(
	${WASM_FLAGS} -mbulk-memory -msimd128 -ffp-contract=off -fno-strict-aliasing
	-fno-delete-null-pointer-checks -w
	-D_WASI_EMULATED_SIGNAL -D_WASI_EMULATED_PROCESS_CLOCKS -D_WASI_EMULATED_MMAN )

set( SHARED_DEFINES SD_SDK_BUILD SD_PUBLIC_BUILD SD_USE_DRAWVERT_SIZE_32 SD_USE_INDEX_SIZE_16 )
set( SHARED_CXX $<$<COMPILE_LANGUAGE:CXX>:-Wno-register> $<$<COMPILE_LANGUAGE:CXX>:-Wno-narrowing> )

# --- idLib (twice: the engine's copy and the game module's own, as on the desktop) ---
file( STRINGS ${GAME}/meson.build IDLIB_LINES REGEX "^ +'src/idlib/[^']+\\.cpp',$" )
set( IDLIB_SOURCES )
foreach( line ${IDLIB_LINES} )
	string( REGEX REPLACE "^ +'([^']+)',$" "\\1" file "${line}" )
	if( NOT file MATCHES "_win\\.cpp$" AND NOT file MATCHES "SysThread_posix" )
		list( APPEND IDLIB_SOURCES ${GAME}/${file} )
	endif()
endforeach()
list( APPEND IDLIB_SOURCES ${GAME}/src/idlib/sys/threading/SysThread_wasi.cpp )
add_library( idlib OBJECT ${IDLIB_SOURCES} )
target_include_directories( idlib PRIVATE ${GAME} ${GAME}/src ${GAME}/src/idlib )
target_compile_definitions( idlib PRIVATE ${SHARED_DEFINES} __IDLIB__ _LIB )
target_compile_options( idlib PRIVATE ${SHARED_CXX} "SHELL:-include ${GAME}/src/idlib/precompiled.h" )

# --- the game module ---
file( GLOB GAMEDECL_SOURCES ${GAME}/src/game/decls/*.cpp )
add_library( gamedecl OBJECT ${GAMEDECL_SOURCES} ${GAME}/src/decllib/DeclType.cpp )
target_include_directories( gamedecl PRIVATE ${GAME} ${GAME}/src ${GAME}/src/game )
target_include_directories( gamedecl SYSTEM PRIVATE ${GL_HEADERS} )
target_compile_definitions( gamedecl PRIVATE ${SHARED_DEFINES} _LIB )
target_compile_options( gamedecl PRIVATE ${SHARED_CXX} )

file( GLOB_RECURSE GAME_SOURCES ${GAME}/src/game/*.cpp )
list( FILTER GAME_SOURCES EXCLUDE REGEX "/decls/|/(Callbacks|SaveGame|GameRules_DeathMatch|GameRules_Multiplayer|ClientProjectile)\\.cpp$" )
add_library( game OBJECT ${GAME_SOURCES} ${GAME}/src/framework/BuildVersion.cpp )
target_include_directories( game PRIVATE ${GAME} ${GAME}/src ${GAME}/src/game )
target_include_directories( game SYSTEM PRIVATE ${GL_HEADERS} )
target_compile_definitions( game PRIVATE ${SHARED_DEFINES} GAME_DLL )
target_compile_options( game PRIVATE ${SHARED_CXX} )
target_precompile_headers( game PRIVATE ${GAME}/src/game/precompiled.h )

# --- third-party C ---
add_library( zlib STATIC
	${ZLIB_SOURCE}/adler32.c ${ZLIB_SOURCE}/compress.c ${ZLIB_SOURCE}/crc32.c ${ZLIB_SOURCE}/deflate.c
	${ZLIB_SOURCE}/inffast.c ${ZLIB_SOURCE}/inflate.c ${ZLIB_SOURCE}/inftrees.c ${ZLIB_SOURCE}/trees.c
	${ZLIB_SOURCE}/uncompr.c ${ZLIB_SOURCE}/zutil.c )
target_include_directories( zlib PUBLIC ${ZLIB_SOURCE} )

file( GLOB OGG_SOURCES ${ENGINE}/src/sound/OggVorbis/oggsrc/*.c ${ENGINE}/src/sound/OggVorbis/vorbissrc/*.c )
list( FILTER OGG_SOURCES EXCLUDE REGEX "/(barkmel|tone|psytune|vorbisenc)\\.c$" )
add_library( oggvorbis STATIC ${OGG_SOURCES} )
target_include_directories( oggvorbis PRIVATE ${ENGINE}/src/sound/OggVorbis ${ENGINE}/src/sound/OggVorbis/vorbissrc )
target_compile_definitions( oggvorbis PRIVATE HAVE_ALLOCA_H )
file( GLOB THEORA_SOURCES ${ENGINE}/src/libs/theora/lib/*.c )
add_library( theora STATIC ${THEORA_SOURCES} )
target_include_directories( theora PRIVATE ${ENGINE}/src/libs/theora/include ${ENGINE}/src/sound/OggVorbis )
target_compile_options( theora PRIVATE "-Dogg_uint64_t=unsigned long long" )

# --- the engine ---
set( ENGINE_INCLUDES ${ENGINE} ${ENGINE}/src )
foreach( dir framework framework/async cm decllib bse sys renderer sound navigation recast/Detour/Include
		recast/Recast/Include sdnet imgui libs/qglLib )
	list( APPEND ENGINE_INCLUDES ${ENGINE}/src/${dir} )
endforeach()
list( APPEND ENGINE_INCLUDES ${STAGE} ${STAGE}/src )
foreach( dir framework framework/async cm decllib bse sys renderer sound sdnet game idlib )
	list( APPEND ENGINE_INCLUDES ${STAGE}/src/${dir} )
endforeach()

function( openetqw_engine target kind )
	execute_process(
		COMMAND ${Python3_EXECUTABLE} ${ENGINE}/tools/build/meson_sources.py --host-system valhalla --target-kind ${kind}
		OUTPUT_VARIABLE list OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY )
	string( REPLACE "\n" ";" list "${list}" )
	list( TRANSFORM list PREPEND ${ENGINE}/ )
	add_library( ${target} OBJECT ${list} )
	target_include_directories( ${target} PRIVATE ${ENGINE_INCLUDES} ${CMAKE_CURRENT_BINARY_DIR} ${VALHALLA_SDK_C}
		${ENGINE}/src/libs/theora/include ${ENGINE}/src/sound/OggVorbis ${ZLIB_SOURCE} )
	target_include_directories( ${target} SYSTEM PRIVATE ${GL_HEADERS} )
	target_compile_definitions( ${target} PRIVATE
		$<$<COMPILE_LANGUAGE:CXX>:ETQW_ENGINE_RECONSTRUCTION> ID_ENABLE_CURL=0 NOUNCRYPT ID_GL_HARDLINK )
	foreach( def ${SHARED_DEFINES} )
		target_compile_definitions( ${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${def}> )
	endforeach()
	target_compile_options( ${target} PRIVATE ${SHARED_CXX}
		"$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${ENGINE}/src/framework/precompiled.h>" )
endfunction()

openetqw_engine( engine_ded dedicated )
target_compile_definitions( engine_ded PRIVATE ID_DEDICATED )

openetqw_engine( engine_client client )
# the renderer's Vulkan and SDL are ours (src/sys/valhalla); handles must be pointers
target_include_directories( engine_client BEFORE PRIVATE ${ENGINE}/src/sys/valhalla/compat )
target_include_directories( engine_client SYSTEM PRIVATE ${VULKAN_HEADERS} )
target_compile_definitions( engine_client PRIVATE USE_SDL3 VK_ENABLE_BETA_EXTENSIONS
	VK_USE_64_BIT_PTR_DEFINES=1 IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS )

# --- the game's symbols, renamed so that only GetGameAPI meets the engine ---
# The C++ runtime's own names and libc++'s stay shared, and so does the type information
# of idException, which the engine throws through the game's frames.
set( ISOLATED_LIST ${CMAKE_CURRENT_BINARY_DIR}/game_objects.txt )
file( GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/game_inputs.txt
	CONTENT "$<TARGET_OBJECTS:game>;$<TARGET_OBJECTS:gamedecl>;$<TARGET_OBJECTS:idlib>" )
add_custom_command( OUTPUT ${ISOLATED_LIST}
	COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/isolate_game.py --out ${CMAKE_CURRENT_BINARY_DIR}/game_isolated
		--list ${CMAKE_CURRENT_BINARY_DIR}/game_inputs.txt --stamp ${ISOLATED_LIST}
		--keep GetGameAPI --keep "_ZTI*idException" --keep "_ZTS*idException"
		--keep "__cpp_exception" --keep "__c_longjmp" --keep "__clang_call_terminate"
	DEPENDS $<TARGET_OBJECTS:game> $<TARGET_OBJECTS:gamedecl> $<TARGET_OBJECTS:idlib>
		${CMAKE_CURRENT_SOURCE_DIR}/isolate_game.py ${CMAKE_CURRENT_BINARY_DIR}/game_inputs.txt
	COMMAND_EXPAND_LISTS VERBATIM )
add_custom_target( game_isolated DEPENDS ${ISOLATED_LIST} )

# place: the module's place in a session (src/sys/valhalla/vh_session.h)
function( openetqw_rom target engine place )
	add_executable( ${target} $<TARGET_OBJECTS:${engine}> $<TARGET_OBJECTS:idlib> ${ENGINE}/src/sys/valhalla/vh_session.cpp )
	target_include_directories( ${target} PRIVATE ${VALHALLA_SDK_C} )
	target_compile_definitions( ${target} PRIVATE ${place} )
	add_dependencies( ${target} game_isolated )
	set_target_properties( ${target} PROPERTIES SUFFIX ".wasm" LINK_DEPENDS ${ISOLATED_LIST} )
	target_link_libraries( ${target} PRIVATE zlib ${ARGN} wasi-emulated-signal wasi-emulated-process-clocks
		wasi-emulated-mman wasi-emulated-getpid unwind setjmp )
	target_link_options( ${target} PRIVATE ${WASM_FLAGS} --no-wasm-opt -mexec-model=reactor -Wl,@${ISOLATED_LIST}
		-Wl,-z,stack-size=8388608 -Wl,--stack-first -Wl,--error-limit=0 )
endfunction()

openetqw_rom( openetqw_ded engine_ded VH_HEADLESS )
openetqw_rom( openetqw_session_server engine_ded VH_SESSION_SERVER )

add_library( valhalla_webgpu STATIC ${VALHALLA_SDK_C}/valhalla_webgpu.c )
target_include_directories( valhalla_webgpu PRIVATE ${VALHALLA_SDK_C} )
openetqw_rom( openetqw_client engine_client VH_SINGLE_MODULE oggvorbis theora valhalla_webgpu )
openetqw_rom( openetqw_session_client engine_client VH_SESSION_CLIENT oggvorbis theora valhalla_webgpu )
