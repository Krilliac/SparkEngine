# Bind the consumer DLL and its sidecar to the installed SDK used at configure.
if(NOT SDK_VERSION MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "Missing installed SDK version")
endif()
file(SHA256 "${MODULE}" _hash)
file(STRINGS "${MODULE}.sparkabi" _version_entry REGEX "^sdk_version=")
file(STRINGS "${MODULE}.sparkabi" _hash_entry REGEX "^binary_sha256=")
if(NOT _version_entry STREQUAL "sdk_version=${SDK_VERSION}" OR
   NOT _hash_entry STREQUAL "binary_sha256=${_hash}")
    message(FATAL_ERROR "Installed FPS consumer ABI sidecar does not match its SDK or binary")
endif()
