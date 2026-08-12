foreach(required_var TEST_ROOT VALIDATOR_PATH)
    if(NOT DEFINED ${required_var} OR "${${required_var}}" STREQUAL "")
        message(FATAL_ERROR "${required_var} is required")
    endif()
endforeach()

set(bundle_path "${TEST_ROOT}/UnexpectedArchitecture.app")
set(binary_path "${bundle_path}/Contents/MacOS/TestBinary")

file(REMOVE_RECURSE "${TEST_ROOT}")
file(MAKE_DIRECTORY "${bundle_path}/Contents/MacOS")
file(COPY_FILE /usr/bin/true "${binary_path}")
file(WRITE "${bundle_path}/Contents/Info.plist" [=[
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>
    <string>TestBinary</string>
    <key>CFBundleIdentifier</key>
    <string>com.ghostmoon.breadbin.arch-validation-test</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
</dict>
</plist>
]=])

execute_process(
    COMMAND "${CMAKE_COMMAND}"
        -DBUNDLE_PATH=${bundle_path}
        -DBINARY_PATH=${binary_path}
        -DEXPECTED_ARCHS=arm64e
        -P "${VALIDATOR_PATH}"
    RESULT_VARIABLE validator_result
    OUTPUT_VARIABLE validator_output
    ERROR_VARIABLE validator_error)

file(REMOVE_RECURSE "${TEST_ROOT}")

if(validator_result EQUAL 0)
    message(FATAL_ERROR
        "Validator accepted unexpected x86_64 architecture alongside arm64e")
endif()
if(NOT "${validator_output}${validator_error}" MATCHES
        "Unexpected architecture.*x86_64")
    message(FATAL_ERROR
        "Validator failed for the wrong reason: ${validator_output}${validator_error}")
endif()

message(STATUS "Validator rejected unexpected x86_64 architecture")
