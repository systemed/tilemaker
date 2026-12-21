cmake_minimum_required(VERSION 3.18)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release")
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" tilemaker_version LIMIT_COUNT 1)
string(STRIP "${tilemaker_version}" tilemaker_version)

project(tilemaker VERSION ${tilemaker_version})

OPTION(TILEMAKER_BUILD_STATIC "Attempt to link dependencies static" OFF)
OPTION(TILEMAKER_WITH_MLT "Support writing MapLibre Tiles (MLT); needs CMake 3.25+" OFF)
set(TILEMAKER_JEMALLOC "AUTO" CACHE STRING "Link the jemalloc allocator: AUTO (when found, on Linux), ON or OFF")
set_property(CACHE TILEMAKER_JEMALLOC PROPERTY STRINGS AUTO ON OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

if("${PROJECT_SOURCE_DIR}" STREQUAL "${PROJECT_BINARY_DIR}")
  message(FATAL_ERROR "In-source builds are not allowed, please use a separate build directory.")
endif()

if (POLICY CMP0074)
  cmake_policy(SET CMP0074 NEW)
endif()

IF (TILEMAKER_BUILD_STATIC)
    MESSAGE (STATUS "Staticly linking with Boost")
    SET (Boost_USE_STATIC_LIBS TRUE)
	SET (CMAKE_FIND_LIBRARY_SUFFIXES ${CMAKE_STATIC_LIBRARY_SUFFIX})
ELSE ()
    MESSAGE (STATUS "Dynamically linking with Boost")
    SET (Boost_USE_STATIC_LIBS FALSE)
ENDIF ()

IF ("${CMAKE_CXX_COMPILER_ID}" STREQUAL "MSVC")
    LINK_DIRECTORIES(${Boost_LIBRARY_DIRS})
ENDIF ()

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
	set(Boost_USE_DEBUG_RUNTIME true)
else()
	set(Boost_USE_DEBUG_RUNTIME false)
endif()

set(BOOST_HAS_SYSTEM false)
set(BOOST_HAS_THROW_EXCEPTION false)

find_package(Boost 1.89 QUIET COMPONENTS filesystem program_options)

if(Boost_FOUND)
	find_package(Boost 1.89 QUIET COMPONENTS throw_exception)
	if(TARGET Boost::throw_exception)
		set(BOOST_HAS_THROW_EXCEPTION true)
	endif()
else()
	find_package(Boost 1.66 REQUIRED COMPONENTS system filesystem program_options)
	set(BOOST_HAS_SYSTEM true)
endif()

find_package(libshp REQUIRED)

find_package(Rapidjson REQUIRED)

find_package(Lua)

if(LUA_FOUND)
	include_directories(${LUA_INCLUDE_DIR})
else()
	find_package(LuaJIT REQUIRED)
	add_definitions(-DLUAJIT)
	include_directories(${LUAJIT_INCLUDE_DIR})
endif()

# The MLT encoder needs C++20; otherwise C++17 is enough, so older compilers still work
if(TILEMAKER_WITH_MLT)
	set(CMAKE_CXX_STANDARD 20)
else()
	set(CMAKE_CXX_STANDARD 17)
endif()
# tilemaker doesn't use coroutines, and Boost.Asio's C++20 coroutine support
# doesn't compile with some Boost versions (e.g. 1.74 in Debian bookworm)
add_compile_definitions(BOOST_ASIO_DISABLE_CO_AWAIT)

if(TILEMAKER_WITH_MLT)
	# The C++ MLT encoder from the MapLibre Tile spec repository. Only the submodules
	# the encoder needs are fetched; set FETCHCONTENT_SOURCE_DIR_MLT to use a local checkout.
	include(FetchContent)
	set(MLT_WITH_JSON OFF CACHE BOOL "" FORCE)
	set(MLT_WITH_TESTS OFF CACHE BOOL "" FORCE)
	set(MLT_WITH_TOOLS OFF CACHE BOOL "" FORCE)
	FetchContent_Declare(mlt
		GIT_REPOSITORY https://github.com/maplibre/maplibre-tile-spec.git
		GIT_TAG a9fa488f54ba5e7edf0151cf61f7b297d76dffe2
		GIT_SUBMODULES cpp/vendor/fsst cpp/vendor/earcut
		SOURCE_SUBDIR cpp)
	FetchContent_MakeAvailable(mlt)
endif()

if(NOT TM_VERSION)
	set(TM_VERSION v${PROJECT_VERSION})
	find_package(Git QUIET)
	if(NOT GIT_FOUND OR NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
		set(TM_VERSION ${TM_VERSION}+nogit)
	else()
		execute_process(
			COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse --short=12 HEAD
			OUTPUT_VARIABLE tm_git_sha
			RESULT_VARIABLE tm_git_sha_result
			ERROR_QUIET
			OUTPUT_STRIP_TRAILING_WHITESPACE)
		execute_process(
			COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" describe --exact-match --tags HEAD
			OUTPUT_VARIABLE tm_git_tag
			RESULT_VARIABLE tm_git_tag_result
			ERROR_QUIET
			OUTPUT_STRIP_TRAILING_WHITESPACE)
		if(tm_git_sha_result EQUAL 0 AND NOT tm_git_sha STREQUAL "")
			set(tm_git_dirty_suffix)
			execute_process(
				COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" diff-index --quiet HEAD --
				RESULT_VARIABLE tm_git_dirty_result
				ERROR_QUIET
				OUTPUT_QUIET)
			if(tm_git_dirty_result EQUAL 1)
				set(tm_git_dirty_suffix .dirty)
			endif()
			if(NOT (tm_git_tag_result EQUAL 0 AND tm_git_tag STREQUAL TM_VERSION AND tm_git_dirty_suffix STREQUAL ""))
				set(TM_VERSION ${TM_VERSION}+g${tm_git_sha}${tm_git_dirty_suffix})
			endif()
		else()
			set(TM_VERSION ${TM_VERSION}+nogit)
		endif()
	endif()
endif()
add_compile_definitions(TM_VERSION=${TM_VERSION})

if(MSVC)
 	find_package(unofficial-sqlite3 CONFIG REQUIRED)
	add_library(SQLite::SQLite3 ALIAS unofficial::sqlite3::sqlite3)
	add_definitions(-D_USE_MATH_DEFINES -DWIN32_LEAN_AND_MEAN -DNOGDI -D__restrict__=__restrict)
	set(THREAD_LIB "")
else()
	find_package(SQLite3 REQUIRED)
	if(NOT TARGET SQLite::SQLite3)
	  add_library(SQLite::SQLite3 IMPORTED UNKNOWN)
	  set_target_properties(SQLite::SQLite3 PROPERTIES
	    IMPORTED_LOCATION "${SQLite3_LIBRARIES}"
	    INTERFACE_INCLUDE_DIRECTORIES "${SQLite3_INCLUDE_DIRS}")
	endif()
	set(THREAD_LIB pthread)
endif()

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/resources/config-schema.json" TILEMAKER_CONFIG_SCHEMA_JSON)
configure_file(
	cmake/config_schema.h.in
	"${CMAKE_BINARY_DIR}/config_schema.h"
	@ONLY)

file(GLOB tilemaker_src_files
	src/attribute_store.cpp
	src/cluster.cpp
	src/config_validator.cpp
	src/coordinates.cpp
	src/coordinates_geom.cpp
	src/declutter.cpp
	src/external/streamvbyte_decode.c
	src/external/streamvbyte_encode.c
	src/external/streamvbyte_zigzag.c
	src/external/libdeflate/lib/adler32.c
	src/external/libdeflate/lib/arm/cpu_features.c
	src/external/libdeflate/lib/crc32.c
	src/external/libdeflate/lib/deflate_compress.c
	src/external/libdeflate/lib/deflate_decompress.c
	src/external/libdeflate/lib/gzip_compress.c
	src/external/libdeflate/lib/gzip_decompress.c
	src/external/libdeflate/lib/utils.c
	src/external/libdeflate/lib/x86/cpu_features.c
	src/external/libdeflate/lib/zlib_compress.c
	src/external/libdeflate/lib/zlib_decompress.c
	src/geojson_processor.cpp
	src/geom.cpp
	src/helpers.cpp
	src/mbtiles.cpp
	src/mmap_allocator.cpp
	src/node_stores.cpp
	src/options_parser.cpp
	src/osm_lua_processing.cpp
	src/osm_mem_tiles.cpp
	src/osm_store.cpp
	src/output_object.cpp
	src/pbf_processor.cpp
	src/pbf_reader.cpp
	src/pmtiles.cpp
	src/pooled_string.cpp
	src/relation_roles.cpp
	src/sharded_node_store.cpp
	src/sharded_way_store.cpp
	src/shared_data.cpp
	src/shp_mem_tiles.cpp
	src/shp_processor.cpp
	src/significant_tags.cpp
	src/simplify_buildings.cpp
	src/sorted_node_store.cpp
	src/sorted_way_store.cpp
	src/tag_map.cpp
	src/tile_coordinates_set.cpp
	src/tile_data.cpp
	src/tile_sorting.cpp
	src/tilemaker.cpp
	src/tile_worker.cpp
	src/visvalingam.cpp
	src/way_stores.cpp
  )
if(TILEMAKER_WITH_MLT)
	list(APPEND tilemaker_src_files src/mlt_writer.cpp)
endif()
add_executable(tilemaker ${tilemaker_src_files})
target_include_directories(tilemaker PRIVATE include)
if(TILEMAKER_WITH_MLT)
	target_compile_definitions(tilemaker PRIVATE TILEMAKER_WITH_MLT)
	target_link_libraries(tilemaker mlt-cpp-encoder)
endif()
target_include_directories(tilemaker PRIVATE ${CMAKE_BINARY_DIR}) # for generated files
target_link_libraries(tilemaker
		${THREAD_LIB} ${CMAKE_DL_LIBS}
		${LUA_LIBRARIES} ${LUAJIT_LIBRARIES}
		shapelib::shp
		SQLite::SQLite3
		Rapidjson::rapidjson
		Boost::filesystem Boost::program_options)
if(BOOST_HAS_SYSTEM)
	target_link_libraries(tilemaker Boost::system)
endif()
if(BOOST_HAS_THROW_EXCEPTION)
	target_link_libraries(tilemaker Boost::throw_exception)
endif()

# jemalloc copes much better than glibc's allocator with many threads allocating and
# freeing small objects: the planet takes about 12% less time with it
if(TILEMAKER_JEMALLOC STREQUAL "ON" OR (TILEMAKER_JEMALLOC STREQUAL "AUTO" AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT TILEMAKER_BUILD_STATIC))
	find_library(JEMALLOC_LIBRARY NAMES jemalloc)
	if(JEMALLOC_LIBRARY)
		message(STATUS "Using jemalloc: ${JEMALLOC_LIBRARY}")
		target_link_libraries(tilemaker ${JEMALLOC_LIBRARY})
		target_compile_definitions(tilemaker PRIVATE TILEMAKER_JEMALLOC)
	elseif(TILEMAKER_JEMALLOC STREQUAL "ON")
		message(FATAL_ERROR "TILEMAKER_JEMALLOC is ON, but jemalloc wasn't found")
	else()
		message(STATUS "jemalloc not found, using the default allocator (install libjemalloc-dev for faster large builds)")
	endif()
endif()

include(CheckCxxAtomic)
if(NOT HAVE_CXX11_ATOMIC)
	string(APPEND CMAKE_CXX_STANDARD_LIBRARIES
	" ${LIBATOMIC_LINK_FLAGS}")
endif()

install(FILES docs/man/tilemaker.1 DESTINATION share/man/man1)

add_executable(tilemaker-server server/server.cpp)
target_include_directories(tilemaker-server PRIVATE include)
target_link_libraries(tilemaker-server ${THREAD_LIB} ${CMAKE_DL_LIBS} SQLite::SQLite3 Boost::filesystem Boost::program_options)
if(BOOST_HAS_THROW_EXCEPTION)
	target_link_libraries(tilemaker-server Boost::throw_exception)
endif()

install(TARGETS tilemaker tilemaker-server RUNTIME DESTINATION bin)
