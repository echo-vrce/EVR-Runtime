# Generates ${OUT_HEADER} from keys/cdn_packages_pinned.txt.
# Release builds (EVR_RELEASE_BUILD=1) strip DEV keys and require at least one non-DEV key.
function(evr_generate_cdn_pinned_keys KEYS_FILE OUT_HEADER)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${KEYS_FILE}")
  file(STRINGS "${KEYS_FILE}" _raw_lines)
  set(_release FALSE)
  if(DEFINED ENV{EVR_RELEASE_BUILD} AND "$ENV{EVR_RELEASE_BUILD}" STREQUAL "1")
    set(_release TRUE)
  elseif(EVR_RELEASE_BUILD)
    set(_release TRUE)
  endif()

  set(_filtered "")
  set(_count 0)
  foreach(_line IN LISTS _raw_lines)
    string(STRIP "${_line}" _trimmed)
    if(_trimmed STREQUAL "" OR _trimmed MATCHES "^#")
      continue()
    endif()
    if(_release AND _trimmed MATCHES "^DEV[ \t]+")
      continue()
    endif()
    string(APPEND _filtered "${_trimmed}\\n")
    math(EXPR _count "${_count} + 1")
  endforeach()

  if(_release AND _count EQUAL 0)
    message(FATAL_ERROR "EVR_RELEASE_BUILD=1 requires at least one non-DEV key in ${KEYS_FILE}")
  endif()

  set(_rel_bool "false")
  if(_release)
    set(_rel_bool "true")
  endif()

  get_filename_component(_out_dir "${OUT_HEADER}" DIRECTORY)
  file(MAKE_DIRECTORY "${_out_dir}")
  file(WRITE "${OUT_HEADER}"
    "// Generated from keys/cdn_packages_pinned.txt by cmake/gen_cdn_keys.cmake — do not edit.\n"
    "#pragma once\n"
    "namespace evr_cdn {\n"
    "inline constexpr const char* kCdnPackagesPinnedText = \"${_filtered}\";\n"
    "inline constexpr bool kCdnReleaseBuild = ${_rel_bool};\n"
    "}  // namespace evr_cdn\n"
  )
endfunction()
