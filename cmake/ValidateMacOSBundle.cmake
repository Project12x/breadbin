foreach(required_var BUNDLE_PATH BINARY_PATH EXPECTED_ARCHS)
    if(NOT DEFINED ${required_var} OR "${${required_var}}" STREQUAL "")
        message(FATAL_ERROR "${required_var} is required")
    endif()
endforeach()

if(NOT IS_DIRECTORY "${BUNDLE_PATH}")
    message(FATAL_ERROR "Bundle does not exist: ${BUNDLE_PATH}")
endif()
if(NOT EXISTS "${BINARY_PATH}")
    message(FATAL_ERROR "Bundle executable does not exist: ${BINARY_PATH}")
endif()

execute_process(
    COMMAND /usr/bin/lipo -archs "${BINARY_PATH}"
    RESULT_VARIABLE lipo_result
    OUTPUT_VARIABLE actual_archs
    ERROR_VARIABLE lipo_error
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT lipo_result EQUAL 0)
    message(FATAL_ERROR "lipo failed: ${lipo_error}")
endif()
string(REPLACE " " ";" actual_arch_list "${actual_archs}")
string(REPLACE "," ";" expected_arch_list "${EXPECTED_ARCHS}")
foreach(actual_arch IN LISTS actual_arch_list)
    list(FIND expected_arch_list "${actual_arch}" arch_index)
    if(arch_index EQUAL -1)
        message(FATAL_ERROR
            "Unexpected architecture ${actual_arch} in ${BINARY_PATH}; expected: ${EXPECTED_ARCHS}")
    endif()
endforeach()
foreach(expected_arch IN LISTS expected_arch_list)
    list(FIND actual_arch_list "${expected_arch}" arch_index)
    if(arch_index EQUAL -1)
        message(FATAL_ERROR
            "Missing ${expected_arch} in ${BINARY_PATH}; found: ${actual_archs}")
    endif()
endforeach()

execute_process(
    COMMAND /usr/bin/plutil -lint "${BUNDLE_PATH}/Contents/Info.plist"
    RESULT_VARIABLE plutil_result
    OUTPUT_VARIABLE plutil_output
    ERROR_VARIABLE plutil_error)
if(NOT plutil_result EQUAL 0)
    message(FATAL_ERROR "Invalid Info.plist: ${plutil_output}${plutil_error}")
endif()

execute_process(
    COMMAND /usr/bin/codesign --force --deep --sign - "${BUNDLE_PATH}"
    RESULT_VARIABLE sign_result
    ERROR_VARIABLE sign_error)
if(NOT sign_result EQUAL 0)
    message(FATAL_ERROR "Ad-hoc signing failed: ${sign_error}")
endif()
execute_process(
    COMMAND /usr/bin/codesign --verify --deep --strict --verbose=2
            "${BUNDLE_PATH}"
    RESULT_VARIABLE verify_result
    ERROR_VARIABLE verify_error)
if(NOT verify_result EQUAL 0)
    message(FATAL_ERROR "Signature verification failed: ${verify_error}")
endif()

message(STATUS
    "Validated ${BUNDLE_PATH} with architectures: ${actual_archs}")
