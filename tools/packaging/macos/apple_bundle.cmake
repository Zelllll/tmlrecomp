set(ENTITLEMENTS_FILE "${CMAKE_CURRENT_LIST_DIR}/entitlements.plist")

set_target_properties(TMLRecompiled PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "${GAME_EXE}"
        MACOSX_BUNDLE_GUI_IDENTIFIER "${GAME_BUNDLE_ID}"
        MACOSX_BUNDLE_BUNDLE_VERSION "1.0.1"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.1"
        MACOSX_BUNDLE_ICON_FILE "AppIcon.icns"
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_BINARY_DIR}/Info.plist
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS ${ENTITLEMENTS_FILE}
)

set(ICNS_FILE "${TML_ICONS_DIR}/AppIcon.icns")
set_source_files_properties("${ICNS_FILE}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
target_sources(TMLRecompiled PRIVATE "${ICNS_FILE}")

configure_file(${CMAKE_CURRENT_LIST_DIR}/Info.plist.in ${CMAKE_BINARY_DIR}/Info.plist @ONLY)
install(TARGETS TMLRecompiled BUNDLE DESTINATION .)

if (NOT EXISTS "${ENTITLEMENTS_FILE}")
    message(FATAL_ERROR "Entitlements file not found at ${ENTITLEMENTS_FILE}")
endif()

set(BUNDLE_RESOURCES "$<TARGET_BUNDLE_DIR:TMLRecompiled>/Contents/Resources")

# Homebrew's SDL2 is sdl2-compat, which dlopens SDL3 from next to itself at startup. Release builds
# use the SDL2 from tools/macos_deps.sh instead.
find_library(SDL3_LIBRARY NAMES SDL3)
if (SDL3_LIBRARY AND SDL2_DIR MATCHES "homebrew")
    set(COPY_SDL3 ${CMAKE_COMMAND} -E copy ${SDL3_LIBRARY} $<TARGET_BUNDLE_DIR:TMLRecompiled>/Contents/Frameworks/libSDL3.dylib)
else()
    set(COPY_SDL3 ${CMAKE_COMMAND} -E true)
endif()

# Relink and copy resources when an asset changes or leaves the bundle.
file(GLOB_RECURSE BUNDLE_ASSETS CONFIGURE_DEPENDS LIST_DIRECTORIES false "${CMAKE_SOURCE_DIR}/assets/*")
list(FILTER BUNDLE_ASSETS EXCLUDE REGEX "[/][.]DS_Store$")
set(BUNDLE_ASSET_LIST "${CMAKE_CURRENT_BINARY_DIR}/bundle-assets.txt")
set(PORT_ASSET_CREDITS "${CMAKE_SOURCE_DIR}/PORT_ASSET_CREDITS.md")
file(GENERATE OUTPUT "${BUNDLE_ASSET_LIST}" CONTENT "$<JOIN:${BUNDLE_ASSETS},\n>\n")
set_property(TARGET TMLRecompiled APPEND PROPERTY LINK_DEPENDS "${BUNDLE_ASSET_LIST}" "${PORT_ASSET_CREDITS}" "${ICNS_FILE}" ${BUNDLE_ASSETS})

add_custom_command(TARGET TMLRecompiled POST_BUILD
    COMMAND ${CMAKE_COMMAND} -D CMAKE_BUILD_TYPE=$<CONFIG> -D CMAKE_GENERATOR=${CMAKE_GENERATOR} -D GAME_EXE=${GAME_EXE} -P ${CMAKE_CURRENT_LIST_DIR}/fixup_bundle.cmake
    COMMAND ${COPY_SDL3}

    # Replace the bundled assets and leave out Finder metadata before signing.
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${BUNDLE_RESOURCES}/assets"
    COMMAND /usr/bin/rsync -rt --exclude=.DS_Store "${CMAKE_SOURCE_DIR}/assets/" "${BUNDLE_RESOURCES}/assets/"
    COMMAND ${CMAKE_COMMAND} -E copy "${PORT_ASSET_CREDITS}" "${BUNDLE_RESOURCES}/"

    COMMAND install_name_tool -add_rpath "@executable_path/../Frameworks/" $<TARGET_FILE:TMLRecompiled>
    COMMAND codesign --verbose=4 --options=runtime --no-strict --sign - --entitlements ${ENTITLEMENTS_FILE} --deep --force $<TARGET_BUNDLE_DIR:TMLRecompiled>

    # Finder shows the bundle folder's own date, which nothing above changes
    COMMAND ${CMAKE_COMMAND} -E touch $<TARGET_BUNDLE_DIR:TMLRecompiled>

    COMMENT "Performing post-build steps for macOS bundle"
    VERBATIM
)
