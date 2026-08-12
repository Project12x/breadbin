foreach(bundle_var
        BREADBIN_STANDALONE_BUNDLE
        BREADBIN_VST3_BUNDLE
        BREADBIN_AU_BUNDLE)
    if(NOT DEFINED ${bundle_var} OR NOT IS_DIRECTORY "${${bundle_var}}")
        message(FATAL_ERROR
            "Cannot install: ${bundle_var} is missing: ${${bundle_var}}")
    endif()
endforeach()
foreach(path_var BREADBIN_RELEASES_DIR BREADBIN_USER_PLUGIN_ROOT)
    if(NOT DEFINED ${path_var} OR "${${path_var}}" STREQUAL "")
        message(FATAL_ERROR "Cannot install: ${path_var} is required")
    endif()
endforeach()

string(TIMESTAMP snapshot_stamp "%Y-%m-%d_%H%M%S")
set(snapshot_dir
    "${BREADBIN_RELEASES_DIR}/${snapshot_stamp}_macos-arm64")
file(MAKE_DIRECTORY "${snapshot_dir}")
file(COPY
    "${BREADBIN_STANDALONE_BUNDLE}"
    "${BREADBIN_VST3_BUNDLE}"
    "${BREADBIN_AU_BUNDLE}"
    DESTINATION "${snapshot_dir}")

set(vst3_dir "${BREADBIN_USER_PLUGIN_ROOT}/VST3")
set(au_dir "${BREADBIN_USER_PLUGIN_ROOT}/Components")
set(vst3_destination "${vst3_dir}/Breadbin.vst3")
set(au_destination "${au_dir}/Breadbin.component")
file(MAKE_DIRECTORY "${vst3_dir}" "${au_dir}")
if(EXISTS "${vst3_destination}")
    file(REMOVE_RECURSE "${vst3_destination}")
endif()
if(EXISTS "${au_destination}")
    file(REMOVE_RECURSE "${au_destination}")
endif()
file(COPY "${BREADBIN_VST3_BUNDLE}" DESTINATION "${vst3_dir}")
file(COPY "${BREADBIN_AU_BUNDLE}" DESTINATION "${au_dir}")

message(STATUS "Preserved Breadbin bundles in ${snapshot_dir}")
message(STATUS "Installed ${vst3_destination}")
message(STATUS "Installed ${au_destination}")
