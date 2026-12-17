cmake_minimum_required(VERSION 3.21)
project(hc_core VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Warnings for our own code; the generated files build with the same set
# (Power of Ten rule 10: zero warnings, generated code included).
add_library(hc_flags INTERFACE)
target_compile_options(hc_flags INTERFACE -Wall -Wextra -Wpedantic)

# The JSON substrate (buffer, arena, DOM parser) — used by the core, the
# generated codecs and the generator alike.
add_library(hc_json STATIC
	src/hc_buf.c
	src/hc_arena.c
	src/hc_json.c
)
target_include_directories(hc_json PUBLIC src)
target_link_libraries(hc_json PRIVATE hc_flags)

# The core library: the runtime plus the generated codecs. The generated
# files are committed (06 §4); core/check.sh regenerates them and fails on
# a difference.
add_library(hc_core STATIC
	src/hc_valid.c
	src/hc_codec.c
	gen/hc_events.c
)
target_include_directories(hc_core PUBLIC src gen)
target_link_libraries(hc_core PUBLIC hc_json)
target_link_libraries(hc_core PRIVATE hc_flags)

# The generator (D49, 13 §5): host tool, no dependencies beyond the JSON
# substrate.
add_executable(defgen
	tools/defgen/main.c
	tools/defgen/util.c
	tools/defgen/sql.c
	tools/defgen/events.c
	tools/defgen/emit_puml.c
	tools/defgen/emit_c.c
)
target_include_directories(defgen PRIVATE tools/defgen)
target_link_libraries(defgen PRIVATE hc_json hc_flags)

enable_testing()

add_executable(test_roundtrip tests/test_roundtrip.c)
target_link_libraries(test_roundtrip PRIVATE hc_core hc_flags)
add_test(NAME roundtrip COMMAND test_roundtrip)

# The schema must be executable SQL; this smoke test runs it on an
# in-memory database (skipped when the system SQLite is not found).
find_package(SQLite3 QUIET)
if(SQLite3_FOUND)
	add_executable(test_schema tests/test_schema.c)
	target_link_libraries(test_schema PRIVATE SQLite::SQLite3 hc_flags)
	add_test(NAME schema COMMAND test_schema
		"${CMAKE_CURRENT_SOURCE_DIR}/schema.sql")
else()
	message(STATUS "SQLite3 not found: the schema smoke test is skipped")
endif()
