# Exercise the CLI as a consumer: success must include stable, parseable
# full + LOD rows and edited rows, not just an exit status.
foreach(run RANGE 1 2)
    execute_process(COMMAND "${TEST_EXE}" --hash-corpus 1 97
        RESULT_VARIABLE status OUTPUT_VARIABLE report ERROR_VARIABLE errors
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "--hash-corpus failed (${status}): ${errors}")
    endif()
    if(run EQUAL 1)
        set(reference "${report}")
    elseif(NOT report STREQUAL reference)
        message(FATAL_ERROR "--hash-corpus output differs between identical runs")
    endif()
endforeach()

string(REPLACE "\n" ";" rows "${report}")
list(LENGTH rows count)
if(NOT count EQUAL 6)
    message(FATAL_ERROR "Expected 3 full/LOD and 3 edited rows, got ${count}:\n${report}")
endif()
set(seeds 1337 4242 9001)
foreach(i RANGE 0 2)
    list(GET seeds ${i} seed)
    list(GET rows ${i} full)
    math(EXPR edited_index "${i} + 3")
    list(GET rows ${edited_index} edited)
    set(counts "opaque=[0-9]+/[0-9]+ water=[0-9]+/[0-9]+")
    if(NOT full MATCHES "^HASH seed=${seed} chunk=[(]-194,-194[)] ${counts} lod=[0-9]+/[0-9]+ hash=0x[0-9a-f]+ lodHash=0x[0-9a-f]+$"
       OR NOT edited MATCHES "^HASH seed=${seed} chunk=edited ${counts} hash=0x[0-9a-f]+$")
        message(FATAL_ERROR "Unexpected hash corpus rows:\n${full}\n${edited}")
    endif()
endforeach()
