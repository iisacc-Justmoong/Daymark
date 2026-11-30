# A distributor may select its own Developer ID; development installs remain ad-hoc.
if(DEFINED ENV{DAYMARK_SIGNING_IDENTITY} AND NOT "$ENV{DAYMARK_SIGNING_IDENTITY}" STREQUAL "")
    set(DAYMARK_CODESIGN_OPTIONS --sign "$ENV{DAYMARK_SIGNING_IDENTITY}" --options runtime --timestamp)
else()
    set(DAYMARK_CODESIGN_OPTIONS --sign - --timestamp=none)
endif()

