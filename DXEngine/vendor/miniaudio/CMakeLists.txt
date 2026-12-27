# Ours, not miniaudio's (it is one header).
# Optimised in Debug too: it works against the clock, a hundredth of a second at a time. (The flags of this folder alone)
if(MSVC)
    string(REPLACE "/RTC1" "" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
    string(REPLACE "/Od" "/O2" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
    string(REPLACE "/Ob0" "/Ob2" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
endif()
add_library(miniaudio STATIC miniaudio.c)
target_include_directories(miniaudio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(miniaudio
    PUBLIC MA_NO_ENCODING MA_NO_GENERATION MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_WASAPI MA_ENABLE_DSOUND MA_ENABLE_WINMM
    PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(miniaudio PRIVATE /w)
endif()
