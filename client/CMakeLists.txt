# housecraft client — spike 1 (interface), 12 §13.1
#
# Two builds from the same sources:
#   host    — an SDL3 window on Linux, for fast iteration
#   android — libmain.so packaged into an APK without Gradle, using the
#             build machinery that ships inside SDL (aapt2, javac, d8,
#             zip, zipalign, apksigner as CMake custom commands)
#
# Android configuration example:
#   cmake -S client -B client/tmp/build-android-armeabi-v7a -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=$ANDROID_HOME/ndk/28.2.13676358/build/cmake/android.toolchain.cmake \
#     -DANDROID_ABI=armeabi-v7a -DANDROID_PLATFORM=android-24 \
#     -DSDL_ANDROID_HOME=$ANDROID_HOME
#   cmake --build client/tmp/build-android-armeabi-v7a --target hc-apk

cmake_minimum_required(VERSION 3.21)

project(housecraft VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(HC_THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(HC_SDL_DIR "${HC_THIRD_PARTY_DIR}/SDL")
set(HC_LVGL_DIR "${HC_THIRD_PARTY_DIR}/lvgl")

# Warnings for our own code only; the vendored trees build with their own flags.
add_library(hc_flags INTERFACE)
target_compile_options(hc_flags INTERFACE -Wall -Wextra -Wpedantic)

# --- third party -----------------------------------------------------------

if(ANDROID)
    # libSDL3.so travels in the APK and is loaded by SDLActivity's Java glue.
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    # The app Java classes compile against SDL's Java sources; SDL packages
    # them as the SDL3::Jar target when this option is on (off by default
    # for a subproject).
    set(SDL_ANDROID_JAR ON CACHE BOOL "" FORCE)
else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)

add_subdirectory("${HC_SDL_DIR}" third_party/SDL.build)
include(cmake/lvgl.cmake)

# --- the core ----------------------------------------------------------------
# The libraries only: the generator and the core's own tests belong to
# core/build.sh. libsodium comes with the core (third_party/PIN).

set(HC_CORE_LIBRARY_ONLY ON CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../core" core.build)

# mbed TLS (client/third_party/PIN): the channel between devices (12 §7.6);
# its authenticity is the core's signed handshake over it.
include(cmake/mbedtls.cmake)

# --- the application -------------------------------------------------------

add_subdirectory(app)

# --- UI model generator (host only) ----------------------------------------
# client/ui/model.json is the source of truth for the client's page
# inventory, shared behaviour facts and Salt wireframes; uigen validates it
# against the sources/catalogs and writes docs/design/ui. Mirrors decgen's
# role for the core: generated files are committed, client/check.sh fails
# on a difference.
if(NOT ANDROID)
    add_executable(uigen tools/uigen.c)
    target_compile_definitions(uigen PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
    target_link_libraries(uigen PRIVATE hc_json hc_flags)
endif()

# --- the APK (no Gradle), following SDL's own test packaging ---------------

if(ANDROID)
    list(APPEND CMAKE_MODULE_PATH "${HC_SDL_DIR}/cmake/android")
    find_package(SdlAndroid MODULE REQUIRED)
    # SDL's own find ran inside its directory scope; ours needs the platform
    # variables (SDL_ANDROID_PLATFORM_ANDROID_JAR) in this scope.
    find_package(SdlAndroidPlatform MODULE)
    include(SdlAndroidFunctions)

    set(HC_PACKAGE "org.housecraft.client")
    set(HC_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/android/AndroidManifest.xml")

    sdl_create_android_debug_keystore(hc-keystore)
    sdl_android_compile_resources(hc-resources RESFOLDER "${CMAKE_CURRENT_SOURCE_DIR}/android/res")
    sdl_android_link_resources(hc-apk-linked
        MANIFEST "${HC_MANIFEST}"
        PACKAGE "${HC_PACKAGE}"
        RES_TARGETS hc-resources
        MIN_SDK_VERSION 24
        TARGET_SDK_VERSION 31
        ANDROID_JAR "${SDL_ANDROID_PLATFORM_ANDROID_JAR}"
    )

    # Java: our activity and the shims of spike 2 against SDL's jar and
    # the platform jar. Every .java of our package is compiled; a new one
    # needs no line here.
    set(hc_java_dir "${CMAKE_CURRENT_SOURCE_DIR}/java/org/housecraft/client")
    file(GLOB hc_java_sources CONFIGURE_DEPENDS "${hc_java_dir}/*.java")
    set(hc_classes_dir "${CMAKE_BINARY_DIR}/CMakeFiles/hc-java.dir/classes")
    set(hc_jar "${CMAKE_BINARY_DIR}/hc-java.jar")
    file(MAKE_DIRECTORY "${hc_classes_dir}")
    add_custom_command(
        OUTPUT "${hc_jar}"
        COMMAND ${Java_JAVAC_EXECUTABLE} -encoding utf-8 -source 1.8 -target 1.8
            -cp "$<TARGET_PROPERTY:SDL3::Jar,JAR_FILE>:${SDL_ANDROID_PLATFORM_ANDROID_JAR}"
            ${hc_java_sources}
            "$<TARGET_PROPERTY:hc-apk-linked,JAVA_R>"
            -d "${hc_classes_dir}"
        COMMAND ${Java_JAR_EXECUTABLE} cf "${hc_jar}" -C "${hc_classes_dir}" .
        DEPENDS "$<TARGET_PROPERTY:SDL3::Jar,JAR_FILE>" "$<TARGET_PROPERTY:hc-apk-linked,JAVA_R>"
            ${hc_java_sources}
        VERBATIM
    )
    add_custom_target(hc-java DEPENDS "${hc_jar}")
    set_property(TARGET hc-java PROPERTY OUTPUT "${hc_jar}")

    set(hc_dex_dir "${CMAKE_BINARY_DIR}/CMakeFiles/hc-dex.dir")
    file(MAKE_DIRECTORY "${hc_dex_dir}")
    add_custom_command(
        OUTPUT "${hc_dex_dir}/classes.dex"
        COMMAND SdlAndroid::d8
            "$<TARGET_PROPERTY:hc-java,OUTPUT>"
            "$<TARGET_PROPERTY:SDL3::Jar,JAR_FILE>"
            --lib "${SDL_ANDROID_PLATFORM_ANDROID_JAR}"
            --output "${hc_dex_dir}"
        DEPENDS hc-java "${hc_jar}"
        VERBATIM
    )
    add_custom_target(hc-dex DEPENDS "${hc_dex_dir}/classes.dex")
    set_property(TARGET hc-dex PROPERTY OUTPUT "${hc_dex_dir}/classes.dex")

    # Native libraries go into the package stripped; the build tree keeps
    # its symbols for on-device backtraces (ndk-stack).
    set(hc_stripped_dir "${CMAKE_BINARY_DIR}/apk-stripped")
    file(MAKE_DIRECTORY "${hc_stripped_dir}")
    set(hc_main_stripped "${hc_stripped_dir}/libmain.so")
    set(hc_sdl_stripped "${hc_stripped_dir}/libSDL3.so")
    add_custom_command(OUTPUT "${hc_main_stripped}"
        COMMAND ${CMAKE_STRIP} --strip-unneeded -o "${hc_main_stripped}" "$<TARGET_FILE:main>"
        DEPENDS main)
    add_custom_command(OUTPUT "${hc_sdl_stripped}"
        COMMAND ${CMAKE_STRIP} --strip-unneeded -o "${hc_sdl_stripped}" "$<TARGET_FILE:SDL3-shared>"
        DEPENDS SDL3-shared)
    add_custom_target(hc-stripped-libs DEPENDS "${hc_main_stripped}" "${hc_sdl_stripped}")
    add_executable(hc-main-stripped IMPORTED GLOBAL)
    set_target_properties(hc-main-stripped PROPERTIES IMPORTED_LOCATION "${hc_main_stripped}")
    add_executable(hc-sdl-stripped IMPORTED GLOBAL)
    set_target_properties(hc-sdl-stripped PROPERTIES IMPORTED_LOCATION "${hc_sdl_stripped}")

    # Assets and native libraries into the package (flat asset folder).
    file(GLOB hc_assets LIST_DIRECTORIES false "${CMAKE_CURRENT_SOURCE_DIR}/android/assets/*")
    sdl_add_to_apk_unaligned(hc-apk-unaligned
        APK_IN hc-apk-linked
        NAME hc-unaligned.apk
        DEX hc-dex
        NATIVE_LIBS hc-main-stripped hc-sdl-stripped
        ASSETS ${hc_assets}
    )
    add_dependencies(hc-apk-unaligned hc-stripped-libs)
    sdl_apk_align(hc-apk-aligned hc-apk-unaligned NAME hc-aligned.apk)
    sdl_apk_sign(hc-apk hc-apk-aligned KEYSTORE hc-keystore OUTPUT housecraft.apk)
endif()
