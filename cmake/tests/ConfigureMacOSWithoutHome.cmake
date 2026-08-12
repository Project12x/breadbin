foreach(required_var TEST_ROOT SOURCE_ROOT)
    if(NOT DEFINED ${required_var} OR "${${required_var}}" STREQUAL "")
        message(FATAL_ERROR "${required_var} is required")
    endif()
endforeach()

# Catches mutation: interpolating an empty HOME into the install root forms
# /Library/Audio/Plug-Ins instead of rejecting configuration before generation.
file(REMOVE_RECURSE "${TEST_ROOT}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env --unset=HOME
        "${CMAKE_COMMAND}" -S "${SOURCE_ROOT}" -B "${TEST_ROOT}/build"
    RESULT_VARIABLE configure_result
    OUTPUT_VARIABLE configure_output
    ERROR_VARIABLE configure_error)
file(REMOVE_RECURSE "${TEST_ROOT}")

if(configure_result EQUAL 0)
    message(FATAL_ERROR "Configuration accepted an empty HOME")
endif()
if(NOT "${configure_output}${configure_error}" MATCHES "HOME is required")
    message(FATAL_ERROR "Configuration failed for the wrong reason: ${configure_output}${configure_error}")
endif()

message(STATUS "Configuration rejected empty HOME")
