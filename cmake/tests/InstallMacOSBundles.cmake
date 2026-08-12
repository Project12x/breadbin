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
    foreach(test_control
            .BreadbinMacLocal.test-after-vst3
            .BreadbinMacLocal.test-continue-after-vst3
            .BreadbinMacLocal.test-after-au
            .BreadbinMacLocal.test-ack-after-au)
        assert_absent("${path}/${test_control}" "${description} test control")
    endforeach()
endfunction()

function(assert_no_snapshot_or_lock path description)
    assert_absent("${path}/.BreadbinMacLocal.snapshot.lock" "${description} lock")
    file(GLOB snapshots LIST_DIRECTORIES true "${path}/*_macos-arm64")
    if(snapshots)
        message(FATAL_ERROR "${description} snapshots: ${snapshots}")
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
            -DBREADBIN_EXPECTED_USER_PLUGIN_ROOT=${BREADBIN_EXPECTED_USER_PLUGIN_ROOT}
            -DBREADBIN_EXPECTED_RELEASES_DIR=${BREADBIN_EXPECTED_RELEASES_DIR})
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
    if(DEFINED BREADBIN_TEST_SNAPSHOT_TOKEN_SEQUENCE)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_SNAPSHOT_TOKEN_SEQUENCE=${BREADBIN_TEST_SNAPSHOT_TOKEN_SEQUENCE})
    endif()
    if(DEFINED BREADBIN_TEST_SNAPSHOT_STAMP)
        list(APPEND installer_arguments
            -DBREADBIN_TEST_SNAPSHOT_STAMP=${BREADBIN_TEST_SNAPSHOT_STAMP})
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

function(run_concurrent_installers source_root_a source_root_b checkout_a checkout_b
        result_a_var result_b_var output_a_var output_b_var)
    set(runner "${TEST_ROOT}/run-concurrent-installs.sh")
    set(result_a_file "${TEST_ROOT}/result-a")
    set(result_b_file "${TEST_ROOT}/result-b")
    set(output_a_file "${TEST_ROOT}/output-a")
    set(output_b_file "${TEST_ROOT}/output-b")
    set(after_vst3_marker "${plugin_root}/.BreadbinMacLocal.test-after-vst3")
    set(continue_after_vst3 "${plugin_root}/.BreadbinMacLocal.test-continue-after-vst3")
    set(after_au_marker "${plugin_root}/.BreadbinMacLocal.test-after-au")
    set(ack_after_au "${plugin_root}/.BreadbinMacLocal.test-ack-after-au")
    file(WRITE "${runner}" "#!/bin/sh\nset -u\n")
    foreach(label a b)
        if(label STREQUAL "a")
            set(source_root "${source_root_a}")
            set(child_checkout "${checkout_a}")
        else()
            set(source_root "${source_root_b}")
            set(child_checkout "${checkout_b}")
        endif()
        string(CONCAT child_command
            "\"${CMAKE_COMMAND}\" "
            "\"-DBREADBIN_STANDALONE_BUNDLE=${source_root}/Breadbin.app\" "
            "\"-DBREADBIN_VST3_BUNDLE=${source_root}/Breadbin.vst3\" "
            "\"-DBREADBIN_AU_BUNDLE=${source_root}/Breadbin.component\" "
            "\"-DBREADBIN_RELEASES_DIR=${child_checkout}/releases\" "
            "\"-DBREADBIN_USER_PLUGIN_ROOT=${plugin_root}\" "
            "-DBREADBIN_ALLOW_TEST_ROOTS=ON ")
        if(label STREQUAL "a")
            string(APPEND child_command "-DBREADBIN_TEST_PAUSE_AFTER_VST3=ON ")
        else()
            string(APPEND child_command "-DBREADBIN_TEST_SIGNAL_AFTER_AU=ON ")
        endif()
        string(APPEND child_command
            "-P \"${child_checkout}/InstallMacOSBundles.cmake\" "
            "> \"${TEST_ROOT}/output-${label}\" 2>&1 &\n"
            "pid_${label}=$!\n")
        if(label STREQUAL "a")
            file(APPEND "${runner}" "${child_command}")
        else()
            set(child_b_command "${child_command}")
        endif()
    endforeach()
    file(APPEND "${runner}"
        "wait_for_file() {\n"
        "  wait_path=$1\n"
        "  wait_count=0\n"
        "  while test ! -e \"$wait_path\"; do\n"
        "    wait_count=$((wait_count + 1))\n"
        "    test \"$wait_count\" -lt 100 || return 1\n"
        "    /bin/sleep 0.02\n"
        "  done\n"
        "}\n"
        "wait_for_file \"${after_vst3_marker}\" || exit 91\n"
        "${child_b_command}"
        "b_finished_while_a_paused=0\n"
        "if wait_for_file \"${after_au_marker}\"; then\n"
        "  b_finished_while_a_paused=1\n"
        "  /usr/bin/touch \"${ack_after_au}\"\n"
        "fi\n"
        "/usr/bin/touch \"${continue_after_vst3}\"\n"
        "if test \"$b_finished_while_a_paused\" -eq 0; then\n"
        "  wait_for_file \"${after_au_marker}\" || exit 92\n"
        "  /usr/bin/touch \"${ack_after_au}\"\n"
        "fi\n"
        "wait $pid_a\n"
        "result_a=$?\n"
        "wait $pid_b\n"
        "result_b=$?\n"
        "printf '%s' \"$result_a\" > \"${result_a_file}\"\n"
        "printf '%s' \"$result_b\" > \"${result_b_file}\"\n")
    execute_process(COMMAND /bin/sh "${runner}" RESULT_VARIABLE runner_result)
    if(NOT runner_result EQUAL 0)
        message(FATAL_ERROR "Concurrent installer runner failed: ${runner_result}")
    endif()
    file(READ "${result_a_file}" result_a)
    file(READ "${result_b_file}" result_b)
    file(READ "${output_a_file}" output_a)
    file(READ "${output_b_file}" output_b)
    set(${result_a_var} "${result_a}" PARENT_SCOPE)
    set(${result_b_var} "${result_b}" PARENT_SCOPE)
    set(${output_a_var} "${output_a}" PARENT_SCOPE)
    set(${output_b_var} "${output_b}" PARENT_SCOPE)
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

elseif(CASE STREQUAL "SnapshotTokenFalseyValues")
    # Catches mutation: checking an injected value by boolean truthiness makes
    # literal zero select a random token and makes a valid all-zero token vanish.
    set(BREADBIN_TEST_SNAPSHOT_TOKEN "0")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Literal zero snapshot token was accepted")
    endif()
    assert_no_snapshot_or_lock("${releases_dir}"
        "Literal zero token must be rejected before snapshot allocation")

    unset(BREADBIN_TEST_SNAPSHOT_TOKEN)
    set(BREADBIN_TEST_SNAPSHOT_TOKEN_SEQUENCE "0")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Literal zero snapshot token sequence was accepted")
    endif()
    assert_no_snapshot_or_lock("${releases_dir}"
        "Literal zero token sequence must be rejected before snapshot allocation")

    unset(BREADBIN_TEST_SNAPSHOT_TOKEN_SEQUENCE)
    set(BREADBIN_TEST_SNAPSHOT_TOKEN "000000000000000000000000")
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Valid all-zero snapshot token was rejected: ${output}${error}")
    endif()
    file(GLOB zero_token_snapshots LIST_DIRECTORIES true
        "${releases_dir}/*-000000000000000000000000_macos-arm64")
    list(LENGTH zero_token_snapshots zero_token_snapshot_count)
    if(NOT zero_token_snapshot_count EQUAL 1)
        message(FATAL_ERROR "Expected one all-zero-token snapshot, found: ${zero_token_snapshots}")
    endif()

    unset(BREADBIN_TEST_SNAPSHOT_TOKEN)
    set(BREADBIN_TEST_SNAPSHOT_TOKEN_SEQUENCE "000000000000000000000000")
    set(releases_dir "${TEST_ROOT}/sequence-releases")
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Valid all-zero token sequence was rejected: ${output}${error}")
    endif()
    file(GLOB zero_sequence_snapshots LIST_DIRECTORIES true
        "${releases_dir}/*-000000000000000000000000_macos-arm64")
    list(LENGTH zero_sequence_snapshots zero_sequence_snapshot_count)
    if(NOT zero_sequence_snapshot_count EQUAL 1)
        message(FATAL_ERROR "Expected one all-zero-sequence snapshot, found: ${zero_sequence_snapshots}")
    endif()

elseif(CASE STREQUAL "RejectsUnsafeReleaseRoots")
    # Catches mutation: release roots must be canonical and authorized before
    # MAKE_DIRECTORY or LOCK can create anything at the proposed path.
    set(BREADBIN_TEST_USE_EXPECTED_ROOT ON)
    set(BREADBIN_EXPECTED_USER_PLUGIN_ROOT "${plugin_root}")
    set(BREADBIN_EXPECTED_RELEASES_DIR "${TEST_ROOT}/expected-releases")
    set(releases_dir "${TEST_ROOT}/wrong-production-releases")
    run_installer(result output error)
    if(result EQUAL 0)
        message(FATAL_ERROR "Unexpected production release root was accepted")
    endif()
    assert_no_snapshot_or_lock("${releases_dir}"
        "Unexpected production release root must remain untouched")

    set(BREADBIN_TEST_USE_EXPECTED_ROOT OFF)
    set(releases_dir "MacOSInstallUnsafeRelativeReleases")
    run_installer(result output error)
    if(result EQUAL 0)
        file(REMOVE_RECURSE "${releases_dir}")
        message(FATAL_ERROR "Relative test release root was accepted")
    endif()
    assert_no_snapshot_or_lock("${releases_dir}"
        "Relative test release root must remain untouched")

    set(releases_dir "${TEST_ROOT}/release-parent/../escaped-releases")
    run_installer(result output error)
    if(result EQUAL 0)
        file(REMOVE_RECURSE "${TEST_ROOT}/escaped-releases")
        message(FATAL_ERROR "Traversal test release root was accepted")
    endif()
    assert_no_snapshot_or_lock("${TEST_ROOT}/escaped-releases"
        "Traversal test release root must remain untouched")

    file(MAKE_DIRECTORY "${TEST_ROOT}/outside-release")
    file(CREATE_LINK "${TEST_ROOT}/outside-release" "${TEST_ROOT}/linked-releases" SYMBOLIC)
    set(releases_dir "${TEST_ROOT}/linked-releases")
    run_installer(result output error)
    if(result EQUAL 0)
        file(GLOB escaped_snapshots LIST_DIRECTORIES true
            "${TEST_ROOT}/outside-release/*_macos-arm64")
        foreach(escaped_snapshot IN LISTS escaped_snapshots)
            file(REMOVE_RECURSE "${escaped_snapshot}")
        endforeach()
        file(REMOVE "${TEST_ROOT}/outside-release/.BreadbinMacLocal.snapshot.lock")
        message(FATAL_ERROR "Symlinked test release root was accepted")
    endif()
    assert_no_snapshot_or_lock("${TEST_ROOT}/outside-release"
        "Symlinked test release root target must remain untouched")

    set(BREADBIN_TEST_SNAPSHOT_TOKEN "aaaaaaaaaaaaaaaaaaaaaaaa")
    set(releases_dir "/private/tmp")
    run_installer(result output error)
    if(result EQUAL 0)
        file(GLOB broad_root_snapshots LIST_DIRECTORIES true
            "/private/tmp/*-aaaaaaaaaaaaaaaaaaaaaaaa_macos-arm64")
        foreach(broad_root_snapshot IN LISTS broad_root_snapshots)
            file(REMOVE_RECURSE "${broad_root_snapshot}")
        endforeach()
        file(REMOVE "/private/tmp/.BreadbinMacLocal.snapshot.lock")
        message(FATAL_ERROR "/private/tmp itself was accepted as a test release root")
    endif()
    assert_no_snapshot_or_lock("/private/tmp"
        "/private/tmp release root must remain untouched")

elseif(CASE STREQUAL "SnapshotCollisionRetriesWithSequence")
    # Catches mutation: deterministic candidates must be tried in order under
    # the snapshot lock, preserving a colliding directory before retrying.
    set(BREADBIN_TEST_SNAPSHOT_STAMP "2000-01-01_000000")
    set(BREADBIN_TEST_SNAPSHOT_TOKEN "111111111111111111111111")
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Could not pre-create first candidate snapshot: ${output}${error}")
    endif()
    set(first_candidate
        "${releases_dir}/2000-01-01_000000-111111111111111111111111_macos-arm64")
    if(NOT IS_DIRECTORY "${first_candidate}")
        message(FATAL_ERROR "Expected pinned first candidate, missing: ${first_candidate}")
    endif()
    file(WRITE "${first_candidate}/sentinel" "must-not-change")

    unset(BREADBIN_TEST_SNAPSHOT_TOKEN)
    set(BREADBIN_TEST_SNAPSHOT_TOKEN_SEQUENCE
        "111111111111111111111111,222222222222222222222222")
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Snapshot candidate sequence did not retry: ${output}${error}")
    endif()
    assert_file_equals("${first_candidate}/sentinel" "must-not-change"
        "First colliding candidate must remain unchanged")
    set(second_candidate
        "${releases_dir}/2000-01-01_000000-222222222222222222222222_macos-arm64")
    assert_file_equals("${second_candidate}/Breadbin.app/Contents/MacOS/Breadbin" "standalone-new"
        "Second candidate must contain the complete standalone snapshot")
    assert_file_equals("${second_candidate}/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-new"
        "Second candidate must contain the complete VST3 snapshot")
    assert_file_equals("${second_candidate}/Breadbin.component/Contents/MacOS/Breadbin" "au-new"
        "Second candidate must contain the complete AU snapshot")

elseif(CASE STREQUAL "FirstTimeHomeRootCreatesAncestors")
    # Catches mutation: requiring the immediate Plug-Ins parent to exist
    # breaks a valid first-time HOME-relative install.
    set(fake_home "${TEST_ROOT}/fake-home")
    set(plugin_root "${fake_home}/Library/Audio/Plug-Ins")
    set(BREADBIN_EXPECTED_USER_PLUGIN_ROOT "${plugin_root}")
    set(BREADBIN_EXPECTED_RELEASES_DIR "${releases_dir}")
    set(BREADBIN_TEST_USE_EXPECTED_ROOT ON)
    run_installer(result output error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "First-time HOME root install failed: ${output}${error}")
    endif()
    assert_file_equals("${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-new"
        "First-time home root must create VST3 ancestors")
    assert_file_equals("${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" "au-new"
        "First-time home root must create AU ancestors")

elseif(CASE STREQUAL "ConcurrentInstallsKeepPluginPairConsistent")
    # Catches mutation: omitting the user-plugin-root transaction lock allows
    # two successful installs from separate release roots to leave mixed A/B
    # VST3 and AU destinations.
    set(source_a "${TEST_ROOT}/sources-a")
    set(source_b "${TEST_ROOT}/sources-b")
    make_bundle("${source_a}/Breadbin.app" "standalone-a")
    make_bundle("${source_a}/Breadbin.vst3" "vst3-a")
    make_bundle("${source_a}/Breadbin.component" "au-a")
    make_bundle("${source_b}/Breadbin.app" "standalone-b")
    make_bundle("${source_b}/Breadbin.vst3" "vst3-b")
    make_bundle("${source_b}/Breadbin.component" "au-b")
    set(checkout_a "${TEST_ROOT}/checkout-a")
    set(checkout_b "${TEST_ROOT}/checkout-b")
    file(MAKE_DIRECTORY "${checkout_a}" "${checkout_b}")
    file(COPY_FILE "${INSTALLER_PATH}" "${checkout_a}/InstallMacOSBundles.cmake")
    file(COPY_FILE "${INSTALLER_PATH}" "${checkout_b}/InstallMacOSBundles.cmake")
    if(DEFINED BREADBIN_CONCURRENCY_ATTEMPTS)
        set(concurrency_attempts "${BREADBIN_CONCURRENCY_ATTEMPTS}")
    else()
        set(concurrency_attempts 1)
    endif()
    foreach(attempt RANGE 1 ${concurrency_attempts})
        file(REMOVE_RECURSE "${checkout_a}/releases" "${checkout_b}/releases")
        run_concurrent_installers("${source_a}" "${source_b}" "${checkout_a}" "${checkout_b}"
            result_a result_b output_a output_b)
        if(NOT result_a EQUAL 0 OR NOT result_b EQUAL 0)
            message(FATAL_ERROR
                "Concurrent installer child failed on attempt ${attempt}: "
                "A=${result_a}: ${output_a}; B=${result_b}: ${output_b}")
        endif()
        file(READ "${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" vst3_marker)
        file(READ "${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" au_marker)
        if(NOT ((vst3_marker STREQUAL "vst3-a" AND au_marker STREQUAL "au-a")
                OR (vst3_marker STREQUAL "vst3-b" AND au_marker STREQUAL "au-b")))
            message(FATAL_ERROR
                "Concurrent installs left a mixed pair on attempt ${attempt}: "
                "VST3=${vst3_marker}, AU=${au_marker}")
        endif()
        assert_no_transaction_artifacts("${plugin_root}"
            "Concurrent installs must clean transaction artifacts")
    endforeach()

elseif(CASE STREQUAL "TransactionLockTimeoutPreservesInstalledBundles")
    # Catches mutation: waiting indefinitely or continuing without the
    # user-plugin-root lock can replace live bundles while another transaction
    # owns that shared-root critical section.
    make_bundle("${plugin_root}/VST3/Breadbin.vst3" "vst3-old")
    make_bundle("${plugin_root}/Components/Breadbin.component" "au-old")
    set(lock_path "${plugin_root}/.BreadbinMacLocal.install.lock")
    set(lock_ready "${TEST_ROOT}/lock-ready")
    set(lock_holder "${TEST_ROOT}/hold-install-lock.cmake")
    set(lock_runner "${TEST_ROOT}/run-lock-timeout.sh")
    set(lock_result_file "${TEST_ROOT}/lock-timeout-result")
    set(lock_output_file "${TEST_ROOT}/lock-timeout-output")
    file(WRITE "${lock_holder}"
        "file(LOCK \"${lock_path}\" GUARD PROCESS TIMEOUT 1 RESULT_VARIABLE lock_result)\n"
        "if(NOT lock_result STREQUAL \"0\")\n"
        "  message(FATAL_ERROR \"Could not hold test lock: \${lock_result}\")\n"
        "endif()\n"
        "file(TOUCH \"${lock_ready}\")\n"
        "execute_process(COMMAND \"${CMAKE_COMMAND}\" -E sleep 4)\n")
    file(WRITE "${lock_runner}"
        "#!/bin/sh\nset -u\n"
        "\"${CMAKE_COMMAND}\" -P \"${lock_holder}\" > \"${TEST_ROOT}/lock-holder-output\" 2>&1 &\n"
        "holder_pid=$!\n"
        "wait_count=0\n"
        "while test ! -e \"${lock_ready}\"; do\n"
        "  wait_count=$((wait_count + 1))\n"
        "  test \"$wait_count\" -lt 100 || exit 93\n"
        "  /bin/sleep 0.02\n"
        "done\n"
        "\"${CMAKE_COMMAND}\" "
        "\"-DBREADBIN_STANDALONE_BUNDLE=${standalone_bundle}\" "
        "\"-DBREADBIN_VST3_BUNDLE=${vst3_bundle}\" "
        "\"-DBREADBIN_AU_BUNDLE=${au_bundle}\" "
        "\"-DBREADBIN_RELEASES_DIR=${releases_dir}\" "
        "\"-DBREADBIN_USER_PLUGIN_ROOT=${plugin_root}\" "
        "-DBREADBIN_ALLOW_TEST_ROOTS=ON "
        "-DBREADBIN_TEST_PLUGIN_LOCK_TIMEOUT=1 "
        "-P \"${INSTALLER_PATH}\" > \"${lock_output_file}\" 2>&1\n"
        "install_result=$?\n"
        "printf '%s' \"$install_result\" > \"${lock_result_file}\"\n"
        "wait $holder_pid\n")
    execute_process(COMMAND /bin/sh "${lock_runner}" RESULT_VARIABLE runner_result)
    if(NOT runner_result EQUAL 0)
        message(FATAL_ERROR "Lock-timeout runner failed: ${runner_result}")
    endif()
    file(READ "${lock_result_file}" lock_install_result)
    file(READ "${lock_output_file}" lock_install_output)
    if(lock_install_result EQUAL 0)
        message(FATAL_ERROR
            "Install waited past its configured lock timeout and replaced live bundles: ${lock_install_output}")
    endif()
    assert_file_equals("${plugin_root}/VST3/Breadbin.vst3/Contents/MacOS/Breadbin" "vst3-old"
        "VST3 must survive transaction-lock timeout")
    assert_file_equals("${plugin_root}/Components/Breadbin.component/Contents/MacOS/Breadbin" "au-old"
        "AU must survive transaction-lock timeout")
    assert_no_transaction_artifacts("${plugin_root}"
        "Transaction-lock timeout must leave no transaction artifacts")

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
