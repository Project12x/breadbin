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

function(assert_no_transaction_artifacts path description)
    file(GLOB transaction_artifacts LIST_DIRECTORIES true
        "${path}/VST3/.Breadbin.vst3.stage-*"
        "${path}/VST3/.Breadbin.vst3.backup-*"
        "${path}/Components/.Breadbin.component.stage-*"
        "${path}/Components/.Breadbin.component.backup-*")
    if(transaction_artifacts)
        message(FATAL_ERROR "${description}: ${transaction_artifacts}")
    endif()
endfunction()

function(run_installer result output error)
    set(installer_arguments
        -DBREADBIN_STANDALONE_BUNDLE=${standalone_bundle}
        -DBREADBIN_VST3_BUNDLE=${vst3_bundle}
        -DBREADBIN_AU_BUNDLE=${au_bundle}
        -DBREADBIN_RELEASES_DIR=${releases_dir}
        -DBREADBIN_USER_PLUGIN_ROOT=${plugin_root})
    if(BREADBIN_TEST_USE_EXPECTED_ROOT)
        list(APPEND installer_arguments
            -DBREADBIN_EXPECTED_USER_PLUGIN_ROOT=${BREADBIN_EXPECTED_USER_PLUGIN_ROOT})
    else()
        list(APPEND installer_arguments -DBREADBIN_ALLOW_TEST_ROOTS=ON)
    endif()
    if(DEFINED BREADBIN_TEST_FAIL_STAGE_COPY)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_FAIL_STAGE_COPY=${BREADBIN_TEST_FAIL_STAGE_COPY})
    endif()
    if(DEFINED BREADBIN_TEST_FAIL_SECOND_SWAP)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_FAIL_SECOND_SWAP=${BREADBIN_TEST_FAIL_SECOND_SWAP})
    endif()
    if(DEFINED BREADBIN_TEST_FAIL_AU_AFTER_BACKUP)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_FAIL_AU_AFTER_BACKUP=${BREADBIN_TEST_FAIL_AU_AFTER_BACKUP})
    endif()
    if(DEFINED BREADBIN_TEST_SNAPSHOT_TOKEN)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_SNAPSHOT_TOKEN=${BREADBIN_TEST_SNAPSHOT_TOKEN})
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

    set(plugin_root "/private/tmp")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Temporary root itself was accepted")
    endif()
    assert_absent("${releases_dir}" "Temporary root rejection must happen before snapshots")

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
    assert_no_transaction_artifacts("${plugin_root}" "Staged-copy failure must clean transaction artifacts")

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
    assert_no_transaction_artifacts("${plugin_root}" "Second-swap failure must clean transaction artifacts")

elseif(CASE STREQUAL "AuBackupFailureRollsBackInstalledBundles")
    # Catches mutation: after moving the old AU to its backup, a staged AU
    # rename failure must restore both old exact destinations and clean all
    # hidden stages/backups.
    make_bundle("${plugin_root}/VST3/Breadbin.vst3" "vst3-old")
    make_bundle("${plugin_root}/Components/Breadbin.component" "au-old")
    set(BREADBIN_TEST_FAIL_AU_AFTER_BACKUP ON)
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Forced AU post-backup failure unexpectedly installed")
    endif()
    assert_file_equals("${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-old"
        "VST3 must roll back after AU backup failure")
    assert_file_equals("${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" "au-old"
        "AU must restore after its backup failure")
    assert_no_transaction_artifacts("${plugin_root}" "AU backup failure must clean transaction artifacts")

elseif(CASE STREQUAL "SnapshotCollisionDoesNotMerge")
    # Catches mutation: a same-token snapshot collision must fail without
    # merging into the first snapshot; injected tokens may not traverse.
    set(BREADBIN_TEST_SNAPSHOT_TOKEN "../not-a-token")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Traversal snapshot token was accepted")
    endif()
    file(GLOB invalid_token_snapshots LIST_DIRECTORIES true "${releases_dir}/*_macos-arm64")
    if(invalid_token_snapshots)
        message(FATAL_ERROR "Invalid snapshot token created a snapshot: ${invalid_token_snapshots}")
    endif()

    set(BREADBIN_TEST_SNAPSHOT_TOKEN "0123456789abcdef01234567")
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "First fixed-token snapshot install failed: ${output}${error}")
    endif()
    file(GLOB snapshot_dirs LIST_DIRECTORIES true "${releases_dir}/*_macos-arm64")
    list(LENGTH snapshot_dirs snapshot_count)
    if(NOT snapshot_count EQUAL 1)
        message(FATAL_ERROR "Expected one first snapshot, found: ${snapshot_dirs}")
    endif()
    list(GET snapshot_dirs 0 first_snapshot)
    file(WRITE "${first_snapshot}/sentinel" "must-not-merge")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Same fixed-token snapshot collision was accepted")
    endif()
    assert_file_equals("${first_snapshot}/sentinel" "must-not-merge"
        "Same-token collision must not merge snapshot contents")

    file(GLOB snapshot_dirs LIST_DIRECTORIES true "${releases_dir}/*_macos-arm64")
    list(LENGTH snapshot_dirs snapshot_count)
    if(NOT snapshot_count EQUAL 1)
        message(FATAL_ERROR "Invalid token created or changed snapshot directories: ${snapshot_dirs}")
    endif()

elseif(CASE STREQUAL "FirstTimeHomeRootCreatesAncestors")
    # Catches mutation: requiring the immediate Plug-Ins parent to exist
    # breaks a valid first-time HOME-relative install.
    set(fake_home "${TEST_ROOT}/fake-home")
    set(plugin_root "${fake_home}/Library/Audio/Plug-Ins")
    set(BREADBIN_EXPECTED_USER_PLUGIN_ROOT "${plugin_root}")
    set(BREADBIN_TEST_USE_EXPECTED_ROOT ON)
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "First-time HOME root install failed: ${output}${error}")
    endif()
    assert_file_equals("${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-new"
        "First-time home root must create VST3 ancestors")
    assert_file_equals("${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" "au-new"
        "First-time home root must create AU ancestors")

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
    assert_no_transaction_artifacts("${plugin_root}" "Successful install must remove transaction artifacts")
else()
    message(FATAL_ERROR "Unknown CASE: ${CASE}")
endif()

file(REMOVE_RECURSE "${TEST_ROOT}")
message(STATUS "Install helper test passed: ${CASE}")
