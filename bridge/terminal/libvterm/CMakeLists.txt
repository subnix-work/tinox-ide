# libvterm 0.3.3 with corrections, see README.md.
file(GLOB VTERM_SOURCES CONFIGURE_DEPENDS src/*.c)
add_library(vterm STATIC ${VTERM_SOURCES})
target_include_directories(vterm PUBLIC include)
# -fwrapv: arguments of escape sequences are added without checks for overflow and only limited afterwards.
target_compile_options(vterm PRIVATE -std=c99 -fwrapv -w)
set_target_properties(vterm PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden AUTOMOC OFF AUTORCC OFF)
