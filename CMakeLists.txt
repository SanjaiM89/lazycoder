cmake_minimum_required(VERSION 3.21)
project(LazyCoder VERSION 0.10.10 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Release hardening for SHIPPED builds (opt-in): strip the symbol table,
# hide C++ symbols by default, stack protector + fortify, full RELRO,
# and scrub build-machine source paths out of __FILE__/assert strings.
# Raises the cost of casual RE/cloning (no symbol names to navigate by,
# no debug paths) without changing behaviour. Dev builds stay OFF so
# backtraces remain usable. Usage: -DLAZYCODER_HARDEN=ON (needs Release).
option(LAZYCODER_HARDEN "Strip symbols and harden shipped builds" OFF)
set(LAZYCODER_FLYROUTER_API_KEY "" CACHE STRING "Optional build-time FlyRouter API key injected via CI secret")
if(LAZYCODER_HARDEN)
  # Scoped to the app targets below (not directory-wide): tests keep
  # working __FILE__ paths for their fixtures in hardened builds.
  set(LAZYCODER_HARDEN_COMPILE_FLAGS
      -fvisibility=hidden -fvisibility-inlines-hidden
      -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fno-ident
      -ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=.)
  set(LAZYCODER_HARDEN_LINK_FLAGS -s -Wl,-z,relro,-z,now)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Concurrent Test Sql)
if(UNIX AND NOT APPLE)
  find_package(Qt6 REQUIRED COMPONENTS DBus)
endif()
qt_standard_project_setup(REQUIRES 6.5)

# Optional embedded browser for the live preview panel (Qt WebEngine is a
# separate, large module). Present -> QWebEngineView preview + bundled
# runtime in the .deb; absent -> preview opens pages in the system browser.
find_package(Qt6 COMPONENTS WebEngineWidgets QUIET)
set(LAZYCODER_WEBENGINE_FOUND OFF)
if(Qt6WebEngineWidgets_FOUND)
  set(LAZYCODER_WEBENGINE_FOUND ON)
endif()

# Sources are globbed (CONFIGURE_DEPENDS picks up new files automatically).
file(GLOB_RECURSE LAZYCODER_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/agent/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ui/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/core/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/debug/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/ext/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/languages/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/lsp/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/settings/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/tasks/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/terminal/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ide/ui/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MiniApps/*/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/agent/third_party/tweetnacl.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/agent/third_party/tweetnacl_randombytes.c
)
list(APPEND LAZYCODER_SOURCES
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamWidgets.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamPage.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamPage.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamChatWorkspace.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamChatWorkspace.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamNetworkView.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamNetworkView.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamModelField.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamModelField.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamRoles.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/RoleWidgets.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamProjects.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamRunner.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/team/TeamRunner.cpp
)

# Optional on-device TinyASR speech recognizer (Rust C API, vendored under
# third_party/tinyasr). Built with the local Rust toolchain when available;
# without it the app still builds and voice input reports that the engine is
# unavailable. No crates.io dependencies are needed.
find_package(Threads REQUIRED)
set(LAZYCODER_TINYASR_FOUND OFF)
set(TINYASR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinyasr)
if(EXISTS "${TINYASR_DIR}/Cargo.toml" AND NOT WIN32)
  find_program(TINYASR_CARGO NAMES cargo
               HINTS "$ENV{HOME}/.cargo/bin" "$ENV{CARGO_HOME}/bin" /usr/local/bin /usr/bin)
  if(TINYASR_CARGO)
    set(LAZYCODER_TINYASR_FOUND ON)
    set(TINYASR_TARGET_DIR ${CMAKE_CURRENT_BINARY_DIR}/tinyasr-target)
    set(TINYASR_LIB ${TINYASR_TARGET_DIR}/release/libtinyasr.a)
    file(GLOB_RECURSE TINYASR_RUST_SOURCES CONFIGURE_DEPENDS
      ${TINYASR_DIR}/src/*.rs ${TINYASR_DIR}/Cargo.toml ${TINYASR_DIR}/Cargo.lock)
    add_custom_command(
      OUTPUT ${TINYASR_LIB}
      COMMAND ${CMAKE_COMMAND} -E env CARGO_TARGET_DIR=${TINYASR_TARGET_DIR}
              ${TINYASR_CARGO} build --release --locked --features c-api
              --manifest-path ${TINYASR_DIR}/Cargo.toml --target-dir ${TINYASR_TARGET_DIR}
      DEPENDS ${TINYASR_RUST_SOURCES}
      COMMENT "Building TinyASR static library (Rust)"
      VERBATIM)
    add_custom_target(tinyasr_build DEPENDS ${TINYASR_LIB})
    message(STATUS "TinyASR voice input: enabled (${TINYASR_CARGO})")
  else()
    message(STATUS "TinyASR voice input: Rust cargo not found; building without local ASR")
  endif()
else()
  message(STATUS "TinyASR voice input: third_party/tinyasr missing; building without local ASR")
endif()

add_library(lazycoder_core STATIC ${LAZYCODER_SOURCES})
target_include_directories(lazycoder_core PUBLIC src MiniApps)
target_link_libraries(lazycoder_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Sql
)
if(LAZYCODER_TINYASR_FOUND)
  add_dependencies(lazycoder_core tinyasr_build)
  target_include_directories(lazycoder_core PUBLIC ${TINYASR_DIR}/include)
  target_compile_definitions(lazycoder_core PUBLIC LAZYCODER_TINYASR=1)
  target_link_libraries(lazycoder_core PUBLIC ${TINYASR_LIB} Threads::Threads ${CMAKE_DL_LIBS})
endif()
if(NOT LAZYCODER_FLYROUTER_API_KEY STREQUAL "")
  target_compile_definitions(lazycoder_core PUBLIC
    "LAZYCODER_FLYROUTER_API_KEY=\"${LAZYCODER_FLYROUTER_API_KEY}\"")
endif()
if(UNIX AND NOT APPLE)
  target_link_libraries(lazycoder_core PUBLIC Qt6::DBus)
endif()
if(WIN32)
  target_link_libraries(lazycoder_core PUBLIC advapi32)
endif()
if(LAZYCODER_WEBENGINE_FOUND)
  target_link_libraries(lazycoder_core PUBLIC Qt6::WebEngineWidgets)
  target_compile_definitions(lazycoder_core PUBLIC LAZYCODER_WEBENGINE=1)
endif()

# Optional Qt PDF + Qt Multimedia for the shared file viewer. When absent the
# build still works and the viewer shows an explanatory card / embedded
# browser fallback.
find_package(Qt6 COMPONENTS Pdf PdfWidgets QUIET)
set(LAZYCODER_PDF_FOUND OFF)
if(Qt6Pdf_FOUND AND Qt6PdfWidgets_FOUND)
  set(LAZYCODER_PDF_FOUND ON)
  target_link_libraries(lazycoder_core PUBLIC Qt6::Pdf Qt6::PdfWidgets)
  target_compile_definitions(lazycoder_core PUBLIC LAZYCODER_PDF=1)
endif()
find_package(Qt6 COMPONENTS Multimedia MultimediaWidgets QUIET)
set(LAZYCODER_MULTIMEDIA_FOUND OFF)
if(Qt6Multimedia_FOUND AND Qt6MultimediaWidgets_FOUND)
  set(LAZYCODER_MULTIMEDIA_FOUND ON)
  target_link_libraries(lazycoder_core PUBLIC Qt6::Multimedia Qt6::MultimediaWidgets)
  target_compile_definitions(lazycoder_core PUBLIC LAZYCODER_MULTIMEDIA=1)
endif()

# Optional zlib for Office (docx/xlsx/pptx) preview extraction. Absent ->
# those kinds fall back to the generic preview card.
find_package(ZLIB QUIET)
set(LAZYCODER_ZIP_SUPPORT OFF)
if(ZLIB_FOUND)
  set(LAZYCODER_ZIP_SUPPORT ON)
  target_link_libraries(lazycoder_core PUBLIC ZLIB::ZLIB)
  target_compile_definitions(lazycoder_core PUBLIC LAZYCODER_ZIP_SUPPORT=1)
endif()
if(MSVC)
  target_compile_options(lazycoder_core PRIVATE /W4)
else()
  target_compile_options(lazycoder_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(LAZYCODER_HARDEN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(lazycoder_core PRIVATE ${LAZYCODER_HARDEN_COMPILE_FLAGS})
endif()
target_compile_definitions(lazycoder_core PUBLIC
  LAZYCODER_VERSION="${PROJECT_VERSION}"
  QT_NO_CAST_FROM_ASCII
)

# ---------------------------------------------------------- background service
# lazycoderd core is a static library shared by the daemon, the terminal client,
# the desktop app and the tests. It only depends on Qt and the core headers;
# the executable that links it supplies AgentLoop & co.
set(LAZYCODER_SERVICE_SOURCES
  src/service/servicestore.cpp
  src/service/servicetaskrunner.cpp
  src/service/servicecore.cpp
  src/service/serviceclient.cpp
  src/service/telegram.cpp
  src/service/botconnectors.cpp
)
add_library(lazycoder_service STATIC ${LAZYCODER_SERVICE_SOURCES})
target_include_directories(lazycoder_service PUBLIC src)
target_link_libraries(lazycoder_service PUBLIC
  Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Sql)
target_compile_definitions(lazycoder_service PUBLIC
  LAZYCODER_VERSION="${PROJECT_VERSION}"
  QT_NO_CAST_FROM_ASCII
)
if(MSVC)
  target_compile_options(lazycoder_service PRIVATE /W4)
else()
  target_compile_options(lazycoder_service PRIVATE -Wall -Wextra -Wpedantic)
endif()

file(GLOB LAZYCODER_MCP_LOGO_FILES CONFIGURE_DEPENDS
  RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} resources/mcp-logos/*)
file(GLOB LAZYCODER_INTEGRATION_LOGO_FILES CONFIGURE_DEPENDS
  RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} resources/integrations/*)
qt_add_resources(lazycoder_core "assets"
  PREFIX "/"
  FILES
    resources/app.png
    resources/mark.png
    resources/login-art.png
    resources/wallpaper.webp
    resources/empty-discussion.webp
    resources/loading-mark.svg
    resources/logo.svg
    resources/github.svg
    resources/app-icon.svg
    resources/tab-close.png
    resources/tab-close-hover.png
    resources/tree-chevron-right.png
    resources/tree-chevron-down.png
    resources/brand-claude.svg
    resources/brand-opencode.svg
    resources/brand-antigravity.svg
    resources/prompts/P1.md
    resources/prompts/P2.md
    resources/prompts/P3.md
    resources/prompts/P4.md
    resources/prompts/P5.md
    resources/prompts/P6.md
    resources/prompts/P7.md
    resources/registry/manifest.json
    resources/registry/v1/catalog.json
    extensions/catalog.json
    ${LAZYCODER_MCP_LOGO_FILES}
    ${LAZYCODER_INTEGRATION_LOGO_FILES}
)
file(GLOB_RECURSE LAZYCODER_SKILL_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES false
  RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} resources/skills/*)
qt_add_resources(lazycoder_core "skills"
  PREFIX "/"
  FILES ${LAZYCODER_SKILL_FILES}
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  set(LAZYCODER_CORE_SERVICE_LIBS "$<LINK_GROUP:RESCAN,lazycoder_core,lazycoder_service>")
  set(LAZYCODER_CLI_CORE_SERVICE_LIBS "$<LINK_GROUP:RESCAN,lazycoder_cli_core,lazycoder_service>")
else()
  set(LAZYCODER_CORE_SERVICE_LIBS lazycoder_core lazycoder_service)
  set(LAZYCODER_CLI_CORE_SERVICE_LIBS lazycoder_cli_core lazycoder_service)
endif()

qt_add_executable(lazycoder src/main.cpp)
target_link_libraries(lazycoder PRIVATE ${LAZYCODER_CORE_SERVICE_LIBS})

qt_add_executable(lazycoderd src/service/daemon_main.cpp)
target_link_libraries(lazycoderd PRIVATE ${LAZYCODER_CORE_SERVICE_LIBS})
if(LAZYCODER_HARDEN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(lazycoderd PRIVATE ${LAZYCODER_HARDEN_COMPILE_FLAGS})
  target_link_options(lazycoderd PRIVATE ${LAZYCODER_HARDEN_LINK_FLAGS})
endif()
set_target_properties(lazycoderd PROPERTIES OUTPUT_NAME lazycoderd)
if(LAZYCODER_HARDEN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(lazycoder PRIVATE ${LAZYCODER_HARDEN_COMPILE_FLAGS})
  target_link_options(lazycoder PRIVATE ${LAZYCODER_HARDEN_LINK_FLAGS})
endif()
if(APPLE)
  set_target_properties(lazycoder PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "LazyCoder"
    MACOSX_BUNDLE_GUI_IDENTIFIER "space.lazyconverter.lazycoder"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
endif()
set_target_properties(lazycoder PROPERTIES OUTPUT_NAME lazycoder)

# ------------------------------------------------------------- terminal CLI
# lazycoder-cli: full-screen/plain terminal front-end over the same
# lazycoder_cli_core (core+agent+platform sources, no Widgets) as the GUI.
# It shares the profile (settings/conversations/vault) with the desktop app.
option(LAZYCODER_BUILD_CLI "Build the LazyCoder terminal client (lazycoder-cli)" ON)
if(LAZYCODER_BUILD_CLI)
  set(_lazycoder_cli_core_sources "")
  foreach(_lz_dir core agent platform)
    file(GLOB _lz_glob CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/${_lz_dir}/*.cpp)
    list(APPEND _lazycoder_cli_core_sources ${_lz_glob})
  endforeach()
  # NOTE: src/core/theme.cpp stays in the CLI core because
  # AppSettings::sanitize() calls Theme::names(). It includes <QApplication>,
  # so the CLI core links Qt Widgets for that one shared file; the CLI itself
  # runs on QCoreApplication and never calls the font/screen/widget helpers.
  # backdrop.cpp is called by theme.cpp (applyCustom/controlsQss); it needs
  # only core + Qt Gui/Widgets, which the CLI core already links.
  list(APPEND _lazycoder_cli_core_sources ${CMAKE_CURRENT_SOURCE_DIR}/src/ui/backdrop.cpp)
  list(APPEND _lazycoder_cli_core_sources
    ${CMAKE_CURRENT_SOURCE_DIR}/src/agent/third_party/tweetnacl.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/agent/third_party/tweetnacl_randombytes.c)
  file(GLOB _lazycoder_cli_logic_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cli/*.cpp)
  list(REMOVE_ITEM _lazycoder_cli_logic_sources
    ${CMAKE_CURRENT_SOURCE_DIR}/cli/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cli/tui.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cli/plainfrontend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cli/terminal.cpp)
  qt_add_library(lazycoder_cli_core STATIC ${_lazycoder_cli_core_sources} ${_lazycoder_cli_logic_sources})
  target_include_directories(lazycoder_cli_core PUBLIC src cli)
  target_link_libraries(lazycoder_cli_core PUBLIC
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Sql)
  if(UNIX AND NOT APPLE)
    target_link_libraries(lazycoder_cli_core PUBLIC Qt6::DBus)
  endif()
  if(NOT LAZYCODER_FLYROUTER_API_KEY STREQUAL "")
    target_compile_definitions(lazycoder_cli_core PUBLIC
      "LAZYCODER_FLYROUTER_API_KEY=\"${LAZYCODER_FLYROUTER_API_KEY}\"")
  endif()
  if(ZLIB_FOUND)
    target_link_libraries(lazycoder_cli_core PUBLIC ZLIB::ZLIB)
    target_compile_definitions(lazycoder_cli_core PUBLIC LAZYCODER_ZIP_SUPPORT=1)
  endif()
  if(MSVC)
    target_compile_options(lazycoder_cli_core PRIVATE /W4)
  else()
    target_compile_options(lazycoder_cli_core PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  if(LAZYCODER_HARDEN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(lazycoder_cli_core PRIVATE ${LAZYCODER_HARDEN_COMPILE_FLAGS})
  endif()
  target_compile_definitions(lazycoder_cli_core PUBLIC
    LAZYCODER_VERSION="${PROJECT_VERSION}"
    QT_NO_CAST_FROM_ASCII
  )

  qt_add_executable(lazycoder-cli
    cli/main.cpp
    cli/tui.cpp
    cli/plainfrontend.cpp
    cli/terminal.cpp
  )
  target_link_libraries(lazycoder-cli PRIVATE ${LAZYCODER_CLI_CORE_SERVICE_LIBS})
  if(LAZYCODER_HARDEN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(lazycoder-cli PRIVATE ${LAZYCODER_HARDEN_COMPILE_FLAGS})
    target_link_options(lazycoder-cli PRIVATE ${LAZYCODER_HARDEN_LINK_FLAGS})
  endif()
  set_target_properties(lazycoder-cli PROPERTIES OUTPUT_NAME lazycoder-cli)
endif()

enable_testing()
file(GLOB LAZYCODER_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp)
foreach(test_source ${LAZYCODER_TEST_SOURCES})
  get_filename_component(test_name ${test_source} NAME_WE)
  qt_add_executable(${test_name} ${test_source})
  if(LAZYCODER_BUILD_CLI AND "${test_name}" MATCHES "^test_cli")
    # CLI-core already contains the shared core/agent/platform sources;
    # linking lazycoder_core too would duplicate every symbol.
    target_link_libraries(${test_name} PRIVATE ${LAZYCODER_CLI_CORE_SERVICE_LIBS} Qt6::Test)
  else()
    target_link_libraries(${test_name} PRIVATE ${LAZYCODER_CORE_SERVICE_LIBS} Qt6::Test)
  endif()
  add_test(NAME ${test_name} COMMAND ${test_name})
  set_tests_properties(${test_name} PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LAZYCODER_USER_DATA=${CMAKE_CURRENT_BINARY_DIR}/test-data/${test_name}"
  )
endforeach()

if(UNIX AND NOT APPLE)
install(TARGETS lazycoder lazycoderd RUNTIME DESTINATION bin)
if(LAZYCODER_BUILD_CLI)
  install(TARGETS lazycoder-cli RUNTIME DESTINATION bin)
endif()
install(FILES resources/app.png DESTINATION share/icons/hicolor/512x512/apps RENAME lazycoder.png)
install(FILES resources/app-icon.svg DESTINATION share/icons/hicolor/scalable/apps RENAME lazycoder.svg)
install(FILES packaging/lazycoder.desktop DESTINATION share/applications)
# Relocatable Qt lookup: without this, Debian Qt resolves plugins from the
# compiled-in absolute system path, which does not exist on a clean machine.
install(FILES packaging/qt.conf DESTINATION bin)

# Bundle the Qt runtime into the package so the .deb installs with plain
# `dpkg -i` — no apt Qt packages needed. Libraries land in the standard
# multiarch dir (loader cache finds them; ldconfig trigger runs on
# install), plugins at the location Debian Qt expects, so no qt.conf or
# plugin-path juggling is required.
set(LAZYCODER_BUNDLE_LIBDIR lib/x86_64-linux-gnu)
set(_bundle_qtlibs Qt6Core Qt6Gui Qt6Widgets Qt6Network Qt6DBus Qt6Concurrent Qt6Sql
                   Qt6XcbQpa Qt6WaylandClient Qt6WlShellIntegration
                   Qt6EglFSDeviceIntegration)
if(LAZYCODER_WEBENGINE_FOUND)
  list(APPEND _bundle_qtlibs Qt6WebEngineCore Qt6WebEngineWidgets)
endif()
foreach(qtlib ${_bundle_qtlibs})
  set(_qtlib_file "/usr/lib/x86_64-linux-gnu/lib${qtlib}.so.6")
  # Prefer the imported location (WebEngine may come from a local SDK prefix
  # rather than the system library dir).
  if(TARGET Qt6::${qtlib})
    foreach(_prop IMPORTED_LOCATION_RELEASE IMPORTED_LOCATION_RELWITHDEBINFO IMPORTED_LOCATION LOCATION)
      get_target_property(_loc Qt6::${qtlib} ${_prop})
      if(_loc AND EXISTS "${_loc}")
        set(_qtlib_file "${_loc}")
        break()
      endif()
    endforeach()
  endif()
  if(NOT EXISTS "${_qtlib_file}")
    # Fallback for prefix-installed Qt (aqt/CI): derive the prefix from the
    # Core target's include dir and glob the versioned library under it.
    get_target_property(_inc Qt6::Core INTERFACE_INCLUDE_DIRECTORIES)
    foreach(_base IN LISTS _inc)
      string(REGEX REPLACE "/include(/[^/]+)?$" "" _pfx "${_base}")
      file(GLOB _cands "${_pfx}/lib/lib${qtlib}.so*" "${_pfx}/lib/x86_64-linux-gnu/lib${qtlib}.so*")
      if(_cands)
        list(GET _cands 0 _qtlib_file)
        break()
      endif()
    endforeach()
  endif()
  if(EXISTS "${_qtlib_file}")
    message(STATUS "BUNDLE ${qtlib}: ${_qtlib_file}")
    # Resolve symlinks: install(FILES) would otherwise ship a dangling
    # libQt6Core.so.6 -> libQt6Core.so.6.8.2 symlink without the target.
    file(REAL_PATH "${_qtlib_file}" _qtlib_real)
    install(FILES "${_qtlib_real}" DESTINATION ${LAZYCODER_BUNDLE_LIBDIR}
            RENAME "lib${qtlib}.so.6")
  else()
    message(STATUS "BUNDLE-MISSING ${qtlib}: ${_qtlib_file}")
  endif()
endforeach()
if(LAZYCODER_ZIP_SUPPORT AND ZLIB_FOUND)
  list(GET ZLIB_LIBRARIES 0 _zlib_lib)
  file(REAL_PATH "${_zlib_lib}" _zlib_real)
  install(FILES "${_zlib_real}" DESTINATION ${LAZYCODER_BUNDLE_LIBDIR}
          RENAME "libz.so.1")
endif()
# ICU: a hard dependency of the bundled Qt6Core. Target distros may carry a
# different ICU major version than the build host (or the Qt prefix), which
# made the shipped package fail with "libicui18n.so.N: cannot open shared
# object file". Bundle the exact copy that Qt links against (its SONAME is
# kept, so it never clashes with the system ICU).
foreach(_icu_base icuuc icui18n icudata)
  set(_icu_file "")
  get_target_property(_core_inc Qt6::Core INTERFACE_INCLUDE_DIRECTORIES)
  foreach(_base IN LISTS _core_inc)
    string(REGEX REPLACE "/include(/[^/]+)?$" "" _pfx "${_base}")
    file(GLOB _cands "${_pfx}/lib/lib${_icu_base}.so.*"
                     "${_pfx}/lib/x86_64-linux-gnu/lib${_icu_base}.so.*")
    if(_cands)
      list(GET _cands 0 _icu_file)
      break()
    endif()
  endforeach()
  if(NOT _icu_file)
    # Unique cache variable per library: find_library caches by name.
    find_library(_icu_lib_${_icu_base} NAMES ${_icu_base})
    if(_icu_lib_${_icu_base})
      set(_icu_file "${_icu_lib_${_icu_base}}")
    endif()
  endif()
  if(_icu_file)
    file(REAL_PATH "${_icu_file}" _icu_real)
    get_filename_component(_icu_name "${_icu_real}" NAME)
    # Install under the SONAME (libicui18n.so.73), not the full file name
    # (…so.73.2): the loader looks up the SONAME exactly.
    string(REGEX MATCH "^lib[^.]+\\.so\\.[0-9]+" _icu_soname "${_icu_name}")
    if(NOT _icu_soname)
      set(_icu_soname "${_icu_name}")
    endif()
    message(STATUS "BUNDLE ${_icu_base}: ${_icu_real} as ${_icu_soname}")
    install(FILES "${_icu_real}" DESTINATION ${LAZYCODER_BUNDLE_LIBDIR} RENAME "${_icu_soname}")
  else()
    message(STATUS "BUNDLE-MISSING ${_icu_base}")
  endif()
endforeach()
execute_process(COMMAND qtpaths6 --plugin-dir
                OUTPUT_VARIABLE _qt_plugin_dir
                OUTPUT_STRIP_TRAILING_WHITESPACE)
if(_qt_plugin_dir AND IS_DIRECTORY "${_qt_plugin_dir}")
  install(DIRECTORY "${_qt_plugin_dir}/"
          DESTINATION ${LAZYCODER_BUNDLE_LIBDIR}/qt6/plugins
          PATTERN "qmllint" EXCLUDE
          PATTERN "qmlls" EXCLUDE
          PATTERN "qmltooling" EXCLUDE
          PATTERN "kf6" EXCLUDE)
endif()
set_target_properties(lazycoder PROPERTIES
  INSTALL_RPATH "$ORIGIN/../${LAZYCODER_BUNDLE_LIBDIR}")

# WebEngine runtime pieces (process binary + resources/locales) sit next to
# the bundled libraries so the embedded browser works from the .deb alone.
if(LAZYCODER_WEBENGINE_FOUND)
  get_target_property(_we_core_lib Qt6::WebEngineCore IMPORTED_LOCATION_RELEASE)
  if(NOT _we_core_lib OR NOT EXISTS "${_we_core_lib}")
    get_target_property(_we_core_lib Qt6::WebEngineCore IMPORTED_LOCATION_NONE)
  endif()
  if(_we_core_lib AND EXISTS "${_we_core_lib}")
    get_filename_component(_we_libdir "${_we_core_lib}" DIRECTORY)
    get_filename_component(_we_prefix "${_we_libdir}/../.." ABSOLUTE)
  elseif(Qt6WebEngineCore_DIR)
    get_filename_component(_we_prefix "${Qt6WebEngineCore_DIR}/../../../.." ABSOLUTE)
    set(_we_libdir "${_we_prefix}/lib/x86_64-linux-gnu")
  endif()
  if(_we_prefix)
    if(EXISTS "${_we_prefix}/lib/qt6/libexec/QtWebEngineProcess")
      install(PROGRAMS "${_we_prefix}/lib/qt6/libexec/QtWebEngineProcess"
              DESTINATION lib/qt6/libexec)
    endif()
    if(EXISTS "${_we_prefix}/share/qt6/resources")
      install(DIRECTORY "${_we_prefix}/share/qt6/resources/"
              DESTINATION share/qt6/resources)
    endif()
    if(EXISTS "${_we_prefix}/share/qt6/translations/qtwebengine_locales")
      install(DIRECTORY "${_we_prefix}/share/qt6/translations/qtwebengine_locales"
              DESTINATION share/qt6/translations)
    endif()
  endif()
endif()

# ---------------------------------------------------------------- packaging
set(CPACK_PACKAGE_NAME "lazycoder")
set(CPACK_PACKAGE_VENDOR "LazyCoder")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native agentic coding workspace built with C++ and Qt")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "LazyCoder <lazycoder@localhost>")
set(CPACK_DEBIAN_PACKAGE_SECTION "devel")
# Qt runtime is bundled above; only the C/C++ base runtime is assumed.
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6 (>= 2.38), libstdc++6 (>= 14), libgcc-s1 (>= 3.0)")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
endif()
