# How the bridge, its components and its tests are compiled and where the build puts them.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

# tinox.toml and the scripts expect the library and the tests here
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_compile_definitions(_GNU_SOURCE)
add_compile_options(-Wall -Wextra -Wpedantic -Wcast-align -Wformat-security -Wpointer-arith -Wundef
    $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>
    "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-operator-names;-Wnon-virtual-dtor;-Woverloaded-virtual;-Wzero-as-null-pointer-constant;-Werror=return-type;-Werror=init-self>")
add_link_options(-Wl,--enable-new-dtags)
if(NOT TKDE_SANITIZE AND NOT TKDE_FUZZ)
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -Wl,--no-undefined -Wl,--fatal-warnings")
endif()

# Qt without its implicit conversions and without the macros `slots`, `signals`, `emit` and `foreach`
add_compile_definitions(QT_NO_CAST_TO_ASCII QT_NO_CAST_FROM_ASCII QT_NO_CAST_FROM_BYTEARRAY QT_NO_URL_CAST_FROM_STRING
    QT_NO_NARROWING_CONVERSIONS_IN_CONNECT QT_NO_KEYWORDS QT_NO_FOREACH QT_USE_QSTRINGBUILDER)
