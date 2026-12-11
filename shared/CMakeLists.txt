# The code KAI and TAIXU share (README.md), vendored as this folder in both repos, the same to the byte.
#
#   wuja_shared                    the header-only DSP and I/O (wuja/dsp/Primitives.h, wuja/io/Wav.h): no JUCE, so the
#                                  engines, renderers and tests link it as they are
#   wuja_shared_ui (<target>...)   the UI sources (wuja/ui: fonts, the LookAndFeel, the shared controls), compiled into
#                                  each target given with that target's own JUCE settings; the plugin defines
#                                  wuja::ui::style() (wuja/ui/Theme.h) in its own sources
#
# With testing enabled, the test shared.drift compares this folder with the other repo's copy (check-drift.cmake),
# when that repo is found: WUJA_SHARED_OTHER, else ../KAI or ../TAIXU beside this repo, else beside its main checkout
# (for a git worktree).

add_library(wuja_shared INTERFACE)
target_include_directories(wuja_shared INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(wuja_shared INTERFACE cxx_std_20)

function(wuja_shared_ui)
    set(shared "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    foreach(target IN LISTS ARGN)
        target_sources(${target} PRIVATE
            "${shared}/src/ui/Theme.cpp"
            "${shared}/src/ui/LookAndFeel.cpp"
            "${shared}/src/ui/Widgets.cpp")
        target_include_directories(${target} PRIVATE "${shared}/include")
    endforeach()
endfunction()

# The drift test
set(WUJA_SHARED_OTHER "" CACHE PATH
    "The other repo (KAI or TAIXU) whose shared/ the test shared.drift compares with this one (empty: found beside this repo)")
if(BUILD_TESTING OR NOT DEFINED BUILD_TESTING)
    set(wuja_other "${WUJA_SHARED_OTHER}")
    if(wuja_other STREQUAL "")
        execute_process(COMMAND "${CMAKE_COMMAND}" -D "HERE=${CMAKE_CURRENT_SOURCE_DIR}/.." -D FIND_ONLY=1
                                -P "${CMAKE_CURRENT_SOURCE_DIR}/check-drift.cmake"
                        OUTPUT_VARIABLE wuja_other OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
    if(NOT wuja_other STREQUAL "")
        message(STATUS "shared/: the test shared.drift compares it with ${wuja_other}/shared")
        add_test(NAME shared.drift
                 COMMAND "${CMAKE_COMMAND}" -D "HERE=${CMAKE_CURRENT_SOURCE_DIR}/.." -D "OTHER=${wuja_other}"
                         -P "${CMAKE_CURRENT_SOURCE_DIR}/check-drift.cmake")
    else()
        message(STATUS "shared/: no KAI or TAIXU found beside this repo, so no drift test (set WUJA_SHARED_OTHER)")
    endif()
endif()
