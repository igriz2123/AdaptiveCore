# A failure must exit normally with status 1 and name the failing expression.
# Accepting any nonzero status would also accept an unrelated process crash.
execute_process(
    COMMAND "${TEST_EXECUTABLE}" --fail
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
    TIMEOUT 10
)

if(NOT "${result}" STREQUAL "1")
    message(FATAL_ERROR "CHECK failure returned '${result}', expected 1. ${output}${error}")
endif()

string(FIND "${error}" "CHECK failed: 2 + 2 == 5" expression_position)
string(FIND "${error}" "TestCheckTests.cpp:" location_position)
if(expression_position EQUAL -1 OR location_position EQUAL -1)
    message(FATAL_ERROR "CHECK failure did not report its expression and location: ${error}")
endif()
