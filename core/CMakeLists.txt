cmake_minimum_required(VERSION 3.21)
project(hc_core VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Warnings for our own code; the generated files build with the same set
# (Power of Ten rule 10: zero warnings, generated code included).
add_library(hc_core_flags INTERFACE)
target_compile_options(hc_core_flags INTERFACE -Wall -Wextra -Wpedantic)

# libsodium (third_party/PIN), built out of tree by third_party/libsodium.sh
# — core/build.sh runs it for the host; a client build finds the build of
# its own target in the same place.
option(HC_CORE_LIBRARY_ONLY "only the libraries: the client builds the core as a subproject" OFF)
set(HC_SODIUM_TARGET "host")
if(ANDROID)
	set(HC_SODIUM_TARGET "${ANDROID_ABI}")
endif()
set(HC_SODIUM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../tmp/libsodium/${HC_SODIUM_TARGET}"
	CACHE PATH "the libsodium build for this target")
if(NOT EXISTS "${HC_SODIUM_DIR}/lib/libsodium.a")
	message(FATAL_ERROR "libsodium is not built for ${HC_SODIUM_TARGET}: run third_party/libsodium.sh ${HC_SODIUM_TARGET}")
endif()
add_library(hc_sodium STATIC IMPORTED)
set_target_properties(hc_sodium PROPERTIES
	IMPORTED_LOCATION "${HC_SODIUM_DIR}/lib/libsodium.a"
	INTERFACE_INCLUDE_DIRECTORIES "${HC_SODIUM_DIR}/include"
)

# ICU4C (Unicode License v3, third_party/icu): locale data, formats,
# collation, plurals and case folding (D55). Built out of tree by
# third_party/icu.sh for the host and both ABIs.
set(HC_ICU_TARGET "host")
if(ANDROID)
	set(HC_ICU_TARGET "${ANDROID_ABI}")
endif()
set(HC_ICU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../tmp/icu/${HC_ICU_TARGET}"
	CACHE PATH "the ICU4C build for this target")
if(NOT EXISTS "${HC_ICU_DIR}/lib/libicuuc.a")
	message(FATAL_ERROR "ICU4C is not built for ${HC_ICU_TARGET}: run third_party/icu.sh ${HC_ICU_TARGET}")
endif()
add_library(hc_icu_uc STATIC IMPORTED)
set_target_properties(hc_icu_uc PROPERTIES
	IMPORTED_LOCATION "${HC_ICU_DIR}/lib/libicuuc.a"
	INTERFACE_INCLUDE_DIRECTORIES "${HC_ICU_DIR}/include"
)
add_library(hc_icu_i18n STATIC IMPORTED)
set_target_properties(hc_icu_i18n PROPERTIES
	IMPORTED_LOCATION "${HC_ICU_DIR}/lib/libicui18n.a"
	INTERFACE_INCLUDE_DIRECTORIES "${HC_ICU_DIR}/include"
)
add_library(hc_icu_data STATIC IMPORTED)
set_target_properties(hc_icu_data PROPERTIES
	IMPORTED_LOCATION "${HC_ICU_DIR}/lib/libicudata.a"
)
# qrcodegen (MIT, third_party/qrcodegen): QR codes on location labels
# (02 §5.2); the library's C sources, as standalone files.
add_library(hc_qrcode STATIC
	"${CMAKE_CURRENT_SOURCE_DIR}/../third_party/qrcodegen/qrcodegen.c")
target_include_directories(hc_qrcode PUBLIC
	"${CMAKE_CURRENT_SOURCE_DIR}/../third_party/qrcodegen")
target_compile_options(hc_qrcode PRIVATE -w)

# zstd (BSD-3, third_party/zstd): snapshot compression (12 §8, 13 §4).
file(GLOB HC_ZSTD_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/../third_party/zstd/lib/common/*.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/../third_party/zstd/lib/compress/*.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/../third_party/zstd/lib/decompress/*.c"
)
add_library(hc_zstd STATIC ${HC_ZSTD_SOURCES})
target_include_directories(hc_zstd PUBLIC
	"${CMAKE_CURRENT_SOURCE_DIR}/../third_party/zstd/lib")
target_compile_definitions(hc_zstd PRIVATE ZSTD_DISABLE_ASM)

# SQLite (public domain, third_party/PIN): the amalgamation, built as it is
# for the host and both ABIs — one storage engine on every device. The
# options: no double-quoted strings, no memory statistics, nothing
# deprecated, and no extension loading.
add_library(hc_sqlite STATIC "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sqlite/sqlite3.c")
target_include_directories(hc_sqlite PUBLIC
	"${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sqlite")
target_compile_definitions(hc_sqlite PRIVATE
	SQLITE_DQS=0
	SQLITE_DEFAULT_MEMSTATUS=0
	SQLITE_OMIT_DEPRECATED
	SQLITE_OMIT_LOAD_EXTENSION
	SQLITE_THREADSAFE=1
)

# The JSON substrate (buffer, arena, DOM parser) — used by the core, the
# generated codecs and the generator alike.
add_library(hc_json STATIC
	src/hc_buf.c
	src/hc_arena.c
	src/hc_json.c
)
target_include_directories(hc_json PUBLIC src)
target_link_libraries(hc_json PRIVATE hc_core_flags)

# The core library: the runtime plus the generated codecs. The generated
# files are committed (06 §4); core/check.sh regenerates them and fails on
# a difference. The identity and synchronisation pieces of spike 2
# (12 §13.2) are here: ids, sealing, the announcement, the clocks, the
# message; with spike 3 (12 §13.3) the store: hc_db (the one file that
# calls SQLite), hc_fold and hc_store, over the generated SQL (hc_sql.c);
# and with pairing the device identity and the signed handshake.
add_library(hc_core STATIC
	src/hc_valid.c
	src/hc_codec.c
	gen/hc_events.c
	gen/hc_sql.c
	src/hc_id.c
	src/hc_seal.c
	src/hc_announce.c
	src/hc_vc.c
	src/hc_hlc.c
	src/hc_sync.c
	src/hc_db.c
	src/hc_fold.c
	src/hc_store.c
	src/hc_bundle.c
	src/hc_identity.c
	src/hc_handshake.c
	src/hc_view.c
	src/hc_action.c
	src/hc_money.c
	src/hc_whatif.c
	src/hc_label.c
	src/hc_i18n.c
	gen/hc_catalogs.c
)
target_include_directories(hc_core PUBLIC src gen)
target_link_libraries(hc_core PUBLIC hc_json hc_sodium hc_sqlite hc_zstd
	hc_qrcode hc_icu_i18n hc_icu_uc hc_icu_data)
if(ANDROID)
	target_link_libraries(hc_core PUBLIC c++_static c++abi m)
else()
	target_link_libraries(hc_core PUBLIC stdc++ m)
endif()
target_link_libraries(hc_core PRIVATE hc_core_flags)

if(HC_CORE_LIBRARY_ONLY)
	return()
endif()

# The generator (D49, 13 §5): host tool. Beyond the JSON substrate it links
# the bundled engine, to prepare every projection on the schema at
# generation time (tools/defgen/proj.c).
add_executable(defgen
	tools/defgen/main.c
	tools/defgen/util.c
	tools/defgen/sql.c
	tools/defgen/events.c
	tools/defgen/emit_puml.c
	tools/defgen/emit_c.c
	tools/defgen/emit_sql.c
	tools/defgen/proj.c
	tools/defgen/catalog.c
)
target_include_directories(defgen PRIVATE tools/defgen)
target_link_libraries(defgen PRIVATE hc_json hc_sqlite hc_core_flags)

# The mock data generator (14): a library over the codecs — a payload
# schema that changes without it fails the build — and the host tool. Its
# `merge` profile feeds test_mock (below).
add_library(hc_mock STATIC
	tools/mockgen/mock.c
	tools/mockgen/mock_events.c
	tools/mockgen/mock_life.c
)
target_include_directories(hc_mock PUBLIC tools/mockgen)
target_link_libraries(hc_mock PUBLIC hc_core)
target_link_libraries(hc_mock PRIVATE hc_core_flags)

add_executable(mockgen tools/mockgen/mockgen.c)
target_link_libraries(mockgen PRIVATE hc_mock)

# The measurement harness of 10 §7: fold, snapshot, adopt, search timing.
add_executable(hcbench tools/bench/bench.c)
target_link_libraries(hcbench PRIVATE hc_core hc_core_flags)

enable_testing()

add_executable(test_roundtrip tests/test_roundtrip.c)
target_link_libraries(test_roundtrip PRIVATE hc_core hc_core_flags)
add_test(NAME roundtrip COMMAND test_roundtrip)

# Spike 2 (12 §13.2): sealing, the announcement, the clocks and the
# message, each round-tripped and each rejected where it must be.
add_executable(test_net tests/test_net.c)
target_link_libraries(test_net PRIVATE hc_core hc_core_flags)
add_test(NAME net COMMAND test_net)

# The mock data generator (14): the same seed gives the same bytes; the
# merge profile folds whole on three replicas that receive it in the order
# made, a device's stream at a time, and shuffled, partitioned and
# duplicated — the same tables — and its overlaps land as the merge rules
# say; the week profile folds in order.
add_executable(test_mock tests/test_mock.c)
target_link_libraries(test_mock PRIVATE hc_mock hc_core hc_core_flags)
add_test(NAME mock COMMAND test_mock)

# The schema must be executable SQL; this smoke test runs it on an
# in-memory database of the bundled engine.
add_executable(test_schema tests/test_schema.c)
target_link_libraries(test_schema PRIVATE hc_sqlite hc_core_flags)
add_test(NAME schema COMMAND test_schema
	"${CMAKE_CURRENT_SOURCE_DIR}/schema.sql")

# Spike 3 (12 §13.3): the store and the fold — the schema in the bundled
# engine, the worked merge case of 06 §5.4, pages, convergence under
# shuffled, partitioned and duplicated delivery; and the same store in a
# file, opened three times.
add_executable(test_store tests/test_store.c)
target_link_libraries(test_store PRIVATE hc_core hc_core_flags)
add_test(NAME store COMMAND test_store)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/tmp")
add_test(NAME store_file COMMAND test_store "${CMAKE_BINARY_DIR}/tmp/store-file.db")

# Spike 3 (12 §13.3): the bundle — the log in a file under a passphrase,
# taken back whole, refused when the passphrase, a byte or the end is wrong.
add_executable(test_bundle tests/test_bundle.c)
target_link_libraries(test_bundle PRIVATE hc_core hc_core_flags)
add_test(NAME bundle COMMAND test_bundle "${CMAKE_BINARY_DIR}/tmp")

# Pairing (12 §7.6): the device key pair and the signed handshake, the
# pairing code and the safety number.
add_executable(test_pair tests/test_pair.c)
target_link_libraries(test_pair PRIVATE hc_core hc_core_flags)
add_test(NAME pair COMMAND test_pair "${CMAKE_BINARY_DIR}/tmp")

# The interface's read side (hc_view.h): localized names, stock on hand,
# pages, lookup; and one entry action (hc_action.h).
add_executable(test_view tests/test_view.c)
target_link_libraries(test_view PRIVATE hc_core hc_core_flags)
add_test(NAME view COMMAND test_view)

# Message catalogs and locale rules (09, D55): lookup and fallback,
# CLDR plurals, money and date formats, Unicode case folding, collation.
add_executable(test_i18n tests/test_i18n.c)
target_link_libraries(test_i18n PRIVATE hc_core hc_core_flags)
add_test(NAME i18n COMMAND test_i18n)

# Snapshots and pruning (13 §4, 10 §6, D52, D54): build, prune, fold over
# the baseline, adopt, sequence-collision conflict.
add_executable(test_snapshot tests/test_snapshot.c)
target_link_libraries(test_snapshot PRIVATE hc_core hc_core_flags)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/tmp")
add_test(NAME snapshot COMMAND test_snapshot "${CMAKE_BINARY_DIR}/tmp")

# Orders, deliveries, basket and in-transit money (07 §2–4, D23).
add_executable(test_orders tests/test_orders.c)
target_link_libraries(test_orders PRIVATE hc_core hc_core_flags)
add_test(NAME orders COMMAND test_orders)

# Ledger currencies, exchange rates, locked money and what-if (04, D12,
# D16, D23).
add_executable(test_money tests/test_money.c)
target_link_libraries(test_money PRIVATE hc_core hc_core_flags)
add_test(NAME money COMMAND test_money)

# Kind merge redirects and fuzzy suggestions (02 §3.1, 10 §5).
add_executable(test_kinds tests/test_kinds.c)
target_link_libraries(test_kinds PRIVATE hc_core hc_core_flags)
add_test(NAME kinds COMMAND test_kinds)

# Location codes, catalog/space setup actions and SVG labels (02 §5).
add_executable(test_labels tests/test_labels.c)
target_link_libraries(test_labels PRIVATE hc_core hc_core_flags)
add_test(NAME labels COMMAND test_labels)
