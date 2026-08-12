foreach(required_var TEST_ROOT INSTALLER_PATH CASE)
    if(NOT DEFINED ${required_var} OR "${${required_var}}" STREQUAL "")
        message(FATAL_ERROR "${required_var} is required")
    endif()
endforeach()

function(make_bundle bundle_path marker)
    file(MAKE_DIRECTORY "${bundle_path}/Contents/MacOS")
    file(WRITE "${bundle_path}/Contents/MacOS/Breadbin" "${marker}")
    file(WRITE "${bundle_path}/Contents/Info.plist"
        "<plist><dict><key>CFBundleExecutable</key><string>Breadbin</string></dict></plist>")
endfunction()

function(assert_absent path description)
    if(EXISTS "${path}" OR IS_SYMLINK "${path}")
        message(FATAL_ERROR "${description}: unexpectedly exists: ${path}")
    endif()
endfunction()

function(assert_file_equals path expected description)
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR "${description}: missing ${path}")
    endif()
    file(READ "${path}" actual)
    if(NOT "${actual}" STREQUAL "${expected}")
        message(FATAL_ERROR "${description}: expected '${expected}', got '${actual}'")
    endif()
endfunction()

function(run_installer result output error)
    set(installer_arguments
        -DBREADBIN_STANDALONE_BUNDLE=${standalone_bundle}
        -DBREADBIN_VST3_BUNDLE=${vst3_bundle}
        -DBREADBIN_AU_BUNDLE=${au_bundle}
        -DBREADBIN_RELEASES_DIR=${releases_dir}
        -DBREADBIN_USER_PLUGIN_ROOT=${plugin_root}
        -DBREADBIN_ALLOW_TEST_ROOTS=ON)
    if(DEFINED BREADBIN_TEST_FAIL_STAGE_COPY)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_FAIL_STAGE_COPY=${BREADBIN_TEST_FAIL_STAGE_COPY})
    endif()
    if(DEFINED BREADBIN_TEST_FAIL_SECOND_SWAP)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_FAIL_SECOND_SWAP=${BREADBIN_TEST_FAIL_SECOND_SWAP})
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            ${installer_arguments}
            -P "${INSTALLER_PATH}"
        RESULT_VARIABLE result_value
        OUTPUT_VARIABLE output_value
        ERROR_VARIABLE error_value)
    set(${result} "${result_value}" PARENT_SCOPE)
    set(${output} "${output_value}" PARENT_SCOPE)
    set(${error} "${error_value}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${TEST_ROOT}")
file(MAKE_DIRECTORY "${TEST_ROOT}/sources")
set(standalone_bundle "${TEST_ROOT}/sources/Breadbin.app")
set(vst3_bundle "${TEST_ROOT}/sources/Breadbin.vst3")
set(au_bundle "${TEST_ROOT}/sources/Breadbin.component")
make_bundle("${standalone_bundle}" "standalone-new")
make_bundle("${vst3_bundle}" "vst3-new")
make_bundle("${au_bundle}" "au-new")
set(releases_dir "${TEST_ROOT}/releases")
set(plugin_root "${TEST_ROOT}/plugins")

if(CASE STREQUAL "RejectsSystemAndEscapedRoots")
    # Catches mutation: accepting /Library, ../ traversal, or a symlink escape
    # permits file(REMOVE_RECURSE) outside the user-local/test-owned root.
    set(plugin_root "/Library")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "System plugin root was accepted")
    endif()
    assert_absent("${releases_dir}" "System root rejection must happen before snapshots")

    set(plugin_root "${TEST_ROOT}/plugins/../escaped")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Traversal plugin root was accepted")
    endif()
    assert_absent("${TEST_ROOT}/escaped" "Traversal must not create an escaped destination")

    file(MAKE_DIRECTORY "${TEST_ROOT}/outside-child")
    file(MAKE_DIRECTORY "${TEST_ROOT}/child-parent-root")
    file(CREATE_LINK "${TEST_ROOT}/outside-child" "${TEST_ROOT}/child-parent-root/VST3" SYMBOLIC)
    set(plugin_root "${TEST_ROOT}/child-parent-root")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Symlinked VST3 parent was accepted")
    endif()
    assert_absent("${releases_dir}" "Destination-parent escape must happen before snapshots")
    assert_absent("${TEST_ROOT}/outside-child/Breadbin.vst3" "Symlinked VST3 parent must remain untouched")

    file(MAKE_DIRECTORY "${TEST_ROOT}/outside")
    file(CREATE_LINK "${TEST_ROOT}/outside" "${TEST_ROOT}/linked-root" SYMBOLIC)
    set(plugin_root "${TEST_ROOT}/linked-root")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Symlinked plugin root was accepted")
    endif()
    assert_absent("${TEST_ROOT}/outside/VST3" "Symlink escape must not create VST3")
    assert_absent("${TEST_ROOT}/outside/Components" "Symlink escape must not create Components")

elseif(CASE STREQUAL "StagedCopyFailurePreservesInstalledBundles")
    # Catches mutation: deleting exact destinations before both staged copies
    # complete loses installed bundles on a later staged-copy failure.
    make_bundle("${plugin_root}/VST3/Breadbin.vst3" "vst3-old")
    make_bundle("${plugin_root}/Components/Breadbin.component" "au-old")
    set(BREADBIN_TEST_FAIL_STAGE_COPY ON)
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Forced staged-copy failure unexpectedly installed")
    endif()
    assert_file_equals("${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-old"
        "VST3 must survive staged-copy failure")
    assert_file_equals("${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" "au-old"
        "AU must survive staged-copy failure")

elseif(CASE STREQUAL "SecondSwapFailureRollsBackInstalledBundles")
    # Catches mutation: a failure after the VST3 swap leaves new VST3 paired
    # with old AU instead of restoring the exact pre-install pair.
    make_bundle("${plugin_root}/VST3/Breadbin.vst3" "vst3-old")
    make_bundle("${plugin_root}/Components/Breadbin.component" "au-old")
    set(BREADBIN_TEST_FAIL_SECOND_SWAP ON)
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Forced second-swap failure unexpectedly installed")
    endif()
    assert_file_equals("${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-old"
        "VST3 must roll back after later swap failure")
    assert_file_equals("${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" "au-old"
        "AU must remain after later swap failure")

elseif(CASE STREQUAL "SnapshotCollisionDoesNotMerge")
    # Catches mutation: reusing an existing timestamp directory merges a later
    # snapshot into prior release evidence.
    string(TIMESTAMP snapshot_stamp "%Y-%m-%d_%H%M%S")
    set(existing_snapshot "${releases_dir}/${snapshot_stamp}_macos-arm64")
    file(MAKE_DIRECTORY "${existing_snapshot}")
    file(WRITE "${existing_snapshot}/sentinel" "must-not-merge")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Existing snapshot directory was reused")
    endif()
    assert_file_equals("${existing_snapshot}/sentinel" "must-not-merge"
        "Existing snapshot must remain untouched")
    assert_absent("${existing_snapshot}/Breadbin.app" "Snapshot collision must not copy app")

elseif(CASE STREQUAL "InstallsIntoAllowedTemporaryRoot")
    # Catches mutation: an overly broad cleanup removes unrelated siblings or
    # a successful transaction fails to place exact final bundle names.
    file(MAKE_DIRECTORY "${plugin_root}/VST3/Unrelated.vst3")
    file(WRITE "${plugin_root}/VST3/Unrelated.vst3/sentinel" "keep")
    file(MAKE_DIRECTORY "${plugin_root}/Components/Unrelated.component")
    file(WRITE "${plugin_root}/Components/Unrelated.component/sentinel" "keep")
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Normal temporary-root install failed: ${output}${error}")
    endif()
    assert_file_equals("${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-new"
        "VST3 installed at exact destination")
    assert_file_equals("${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" "au-new"
        "AU installed at exact destination")
    assert_file_equals("${plugin_root}/VST3/Unrelated.vst3/sentinel" "keep"
        "Unrelated VST3 sibling preserved")
    assert_file_equals("${plugin_root}/Components/Unrelated.component/sentinel" "keep"
        "Unrelated AU sibling preserved")
else()
    message(FATAL_ERROR "Unknown CASE: ${CASE}")
endif()

file(REMOVE_RECURSE "${TEST_ROOT}")
message(STATUS "Install helper test passed: ${CASE}")
