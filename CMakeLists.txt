cmake_minimum_required(VERSION 3.24)
project(7zipLX VERSION 0.6.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(SEVENZIP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/7z2606-src" CACHE PATH "Pristine 7-Zip source tree")
set(UPSTREAM_DIR "${CMAKE_CURRENT_BINARY_DIR}/upstream")
set(SEVENZIP_BUILD_ASM OFF CACHE BOOL "Enable x86-64 assembly optimizations (requires asmc, jwasm or uasm)")
option(SEVENZIP_EXTERNAL_CODECS "Build and load the optional 7z.so external codec/format module" ON)

if(NOT EXISTS "${SEVENZIP_SOURCE_DIR}/CPP/7zip/UI/Common/LoadCodecs.h")
  message(FATAL_ERROR
    "7-Zip source not found at ${SEVENZIP_SOURCE_DIR}.\n"
    "Run ./scripts/fetch-7zip.sh, or configure with "
    "-DSEVENZIP_SOURCE_DIR=/path/to/7z2606-src.")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}"
    -DSEVENZIP_SOURCE_DIR=${SEVENZIP_SOURCE_DIR}
    -DUPSTREAM_DIR=${UPSTREAM_DIR}
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PrepareUpstream.cmake"
  RESULT_VARIABLE _prepare_result
)
if(NOT _prepare_result EQUAL 0)
  message(FATAL_ERROR "Preparing the upstream tree failed")
endif()

include(cmake/7zcore_sources.cmake)

set(_7z_asm_replaced_c
  C/7zCrcOpt.c
  C/XzCrc64Opt.c
  C/Sha1Opt.c
  C/Sha256Opt.c
  C/Sort.c
  C/AesOpt.c
  C/LzFindOpt.c
)

set(_7zasm_objects)
if(SEVENZIP_BUILD_ASM)
  if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    message(FATAL_ERROR "SEVENZIP_BUILD_ASM is only implemented for x86-64")
  endif()
  set(SEVENZIP_ASM_COMPILER "" CACHE FILEPATH
      "Assembler for 7-Zip's MASM-syntax sources (asmc, jwasm or uasm)")
  if(NOT SEVENZIP_ASM_COMPILER)
    find_program(_7z_asm_compiler NAMES asmc jwasm uasm)
    if(_7z_asm_compiler)
      set(SEVENZIP_ASM_COMPILER "${_7z_asm_compiler}" CACHE FILEPATH
          "Assembler for 7-Zip's MASM-syntax sources (asmc, jwasm or uasm)" FORCE)
    endif()
  endif()
  if(NOT SEVENZIP_ASM_COMPILER)
    message(FATAL_ERROR
      "SEVENZIP_BUILD_ASM requires asmc, jwasm or uasm.\n"
      "Install asmc (Debian/Ubuntu: asmc-linux) or set -DSEVENZIP_ASM_COMPILER=/path/to/asmc.")
  endif()
  set(_7zasm_sources
    7zCrcOpt.asm
    XzCrc64Opt.asm
    Sha1Opt.asm
    Sha256Opt.asm
    Sort.asm
    AesOpt.asm
    LzFindOpt.asm
    LzmaDecOpt.asm
  )
  get_filename_component(_7zasm_program "${SEVENZIP_ASM_COMPILER}" NAME_WE)
  if(_7zasm_program STREQUAL "jwasm")
    # JWasm does not implement the AES instructions used by AesOpt.asm.
    list(REMOVE_ITEM _7zasm_sources AesOpt.asm)
    list(REMOVE_ITEM _7z_asm_replaced_c C/AesOpt.c)
  endif()
  set(_7zasm_dir "${CMAKE_CURRENT_BINARY_DIR}/7zasm")
  file(MAKE_DIRECTORY "${_7zasm_dir}")
  set(_7zasm_deps)
  foreach(_name IN LISTS _7zasm_sources)
    get_filename_component(_stem "${_name}" NAME_WE)
    set(_obj "${_7zasm_dir}/${_stem}.o")
    add_custom_command(
      OUTPUT "${_obj}"
      COMMAND "${SEVENZIP_ASM_COMPILER}" -nologo -c -fpic -elf64
              -DABI_LINUX -I"${UPSTREAM_DIR}/Asm/x86"
              "-Fo${_obj}" "${UPSTREAM_DIR}/Asm/x86/${_name}"
      DEPENDS "${UPSTREAM_DIR}/Asm/x86/${_name}" "${UPSTREAM_DIR}/Asm/x86/7zAsm.asm"
              "${SEVENZIP_ASM_COMPILER}"
      WORKING_DIRECTORY "${UPSTREAM_DIR}/CPP/7zip/Bundles/Format7zF"
      COMMENT "Assembling ${_name}"
      VERBATIM)
    list(APPEND _7zasm_objects "${_obj}")
    list(APPEND _7zasm_deps "${_obj}")
  endforeach()
  add_custom_target(7zasm DEPENDS ${_7zasm_deps})
endif()

set(_7zcore_paths)
foreach(_src IN LISTS SEVENZIP_CORE_SOURCES)
  if(SEVENZIP_BUILD_ASM AND _src IN_LIST _7z_asm_replaced_c)
    continue()
  endif()
  list(APPEND _7zcore_paths "${UPSTREAM_DIR}/${_src}")
endforeach()

add_library(7zcore SHARED
  ${_7zcore_paths}
  ${_7zasm_objects}
  "${CMAKE_CURRENT_SOURCE_DIR}/src/backend/MyInitGuid.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/backend/WorkDirSettingsPosix.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/backend/FolderSortPosix.cpp"
  "${UPSTREAM_DIR}/CPP/Windows/DLL.cpp"
)
target_include_directories(7zcore PUBLIC
  "${UPSTREAM_DIR}/C"
  "${UPSTREAM_DIR}/CPP"
  "${UPSTREAM_DIR}/CPP/7zip"
)
target_compile_definitions(7zcore PUBLIC
  _FILE_OFFSET_BITS=64
  _LARGEFILE_SOURCE
  _REENTRANT
)
if(SEVENZIP_EXTERNAL_CODECS)
  target_compile_definitions(7zcore PUBLIC Z7_EXTERNAL_CODECS)
endif()
if(SEVENZIP_BUILD_ASM)
  target_compile_definitions(7zcore PRIVATE Z7_LZMA_DEC_OPT)
  add_dependencies(7zcore 7zasm)
endif()
target_compile_options(7zcore PRIVATE
  -fPIC
  -Wno-unused-parameter
  -Wno-unused-variable
  -Wno-sign-compare
  -Wno-missing-field-initializers
)
find_package(Threads REQUIRED)
target_link_libraries(7zcore PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

if(SEVENZIP_EXTERNAL_CODECS)
  find_program(SEVENZIP_MAKE_PROGRAM NAMES make gmake)
  if(NOT SEVENZIP_MAKE_PROGRAM)
    message(FATAL_ERROR "SEVENZIP_EXTERNAL_CODECS=ON requires make to build 7z.so")
  endif()
  set(SEVENZIP_PLUGIN "${CMAKE_BINARY_DIR}/7z.so")
  set(SEVENZIP_PLUGIN_OBJDIR "${CMAKE_BINARY_DIR}/7zplugin")
  add_custom_command(
    OUTPUT "${SEVENZIP_PLUGIN}"
    COMMAND "${SEVENZIP_MAKE_PROGRAM}" -f makefile.gcc -j
            "O=${SEVENZIP_PLUGIN_OBJDIR}"
            "LDFLAGS_STATIC=-Wl,-Bsymbolic"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${SEVENZIP_PLUGIN_OBJDIR}/7z.so" "${SEVENZIP_PLUGIN}"
    WORKING_DIRECTORY "${UPSTREAM_DIR}/CPP/7zip/Bundles/Format7zF"
    COMMENT "Building optional external 7z.so codec/format module"
    VERBATIM
  )
  add_custom_target(7zplugin ALL DEPENDS "${SEVENZIP_PLUGIN}")
endif()

find_package(Qt6 6.4 COMPONENTS Core Gui Widgets Concurrent REQUIRED)
# Notifications, "Show in File Manager" and progress on the dock icon.
find_package(Qt6 6.4 QUIET COMPONENTS DBus)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

add_library(7ziplx_backend STATIC
  src/backend/ProgressState.cpp
  src/backend/PromptDispatcher.cpp
  src/backend/Unicode.cpp
  src/backend/PropVariantQt.cpp
  src/backend/SevenZipEngine.cpp
  src/backend/SystemError.cpp
  src/backend/ExtractArchive.cpp
  src/backend/ChecksumFile.cpp
  src/backend/ArchiveSession.cpp
  src/backend/CompressOperation.cpp
  src/backend/ArchiveTypes.cpp
  src/backend/ShellCommand.cpp
  src/backend/LocalFileOperation.cpp
  src/backend/ArchiveWriteBack.cpp
  src/backend/MessageDialog.cpp
  src/backend/InputDialog.cpp
  src/backend/HashOperation.cpp
  src/backend/BenchmarkOperation.cpp
)
target_include_directories(7ziplx_backend PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(7ziplx_backend PRIVATE
  _FILE_OFFSET_BITS=64
  _LARGEFILE_SOURCE
  _REENTRANT
)
target_link_libraries(7ziplx_backend PUBLIC
  7zcore
  Qt6::Core
  Qt6::Gui
  Qt6::Widgets
)

add_library(7ziplx_ui STATIC
  resources/app.qrc
  src/app/MainWindow.cpp
  src/app/OperationRunner.cpp
  src/app/ExternalToolController.cpp
  src/app/HashController.cpp
  src/app/TransferController.cpp
  src/app/CommandLine.cpp
  src/app/DesktopServices.cpp
  src/app/FileManagerMenus.cpp
  src/models/FileTypeIcons.cpp
  src/models/LocalFsModel.cpp
  src/models/RootModel.cpp
  src/models/ArchiveFolderModel.cpp
  src/ui/Theme.cpp
  src/ui/dialogs/ProgressDialog.cpp
  src/ui/dialogs/ExtractDialog.cpp
  src/ui/dialogs/CompressDialog.cpp
  src/ui/dialogs/HashResultDialog.cpp
  src/ui/dialogs/OptionsDialog.cpp
  src/ui/dialogs/AboutDialog.cpp
  src/ui/dialogs/BenchmarkDialog.cpp
  src/ui/widgets/FilePanel.cpp
  src/ui/widgets/FileView.cpp
  src/ui/widgets/PanelTransfer.cpp
  src/ui/widgets/PathLineEdit.cpp
)
target_link_libraries(7ziplx_ui PUBLIC 7ziplx_backend Qt6::Widgets Qt6::Concurrent)
target_compile_definitions(7ziplx_ui PUBLIC SEVENZIPLX_VERSION="${PROJECT_VERSION}")
if(TARGET Qt6::DBus)
  target_link_libraries(7ziplx_ui PUBLIC Qt6::DBus)
  target_compile_definitions(7ziplx_ui PRIVATE SEVENZIPLX_HAVE_DBUS)
else()
  message(STATUS "Qt6::DBus not found; notifications and Show in File Manager are disabled")
endif()

add_executable(7ziplx src/main.cpp)
target_link_libraries(7ziplx PRIVATE 7ziplx_ui)
if(SEVENZIP_EXTERNAL_CODECS)
  add_dependencies(7ziplx 7zplugin)
endif()

# The 7-Zip menu inside GNOME Files.  Without the development files of
# Nautilus, the Python version of the same menu is what remains.
option(NAUTILUS_EXTENSION "Build the GNOME Files extension when possible" ON)
set(SEVENZIPLX_HAVE_NAUTILUS OFF)
if(NAUTILUS_EXTENSION)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(NAUTILUS IMPORTED_TARGET libnautilus-extension-4)
  endif()
  if(NAUTILUS_FOUND)
    set(SEVENZIPLX_HAVE_NAUTILUS ON)
    add_library(7ziplx-nautilus MODULE src/integration/nautilus-extension.c)
    target_link_libraries(7ziplx-nautilus PRIVATE PkgConfig::NAUTILUS)
    set_target_properties(7ziplx-nautilus PROPERTIES C_STANDARD 11 C_VISIBILITY_PRESET hidden)
  else()
    message(STATUS "libnautilus-extension-4 not found; GNOME Files needs python3-nautilus for the 7-Zip menu")
  endif()
endif()

option(BUILD_SCREENSHOTS "Build the README screenshot generator" OFF)
if(BUILD_SCREENSHOTS)
  add_executable(7ziplx-screenshots tools/screenshot_app.cpp)
  target_compile_definitions(7ziplx-screenshots PRIVATE
    SCREENSHOT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(7ziplx-screenshots PRIVATE 7ziplx_ui)
endif()

include(CTest)
if(BUILD_TESTING)
  find_package(Qt6 6.4 QUIET COMPONENTS Test)
  if(Qt6Test_FOUND)
    add_executable(7ziplx_tests tests/test_archive_operations.cpp)
    target_link_libraries(7ziplx_tests PRIVATE 7ziplx_backend Qt6::Test)
    add_test(NAME archive_operations COMMAND 7ziplx_tests)
    set_tests_properties(archive_operations PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0:halt_on_error=1"
      TIMEOUT 300)

    add_executable(7ziplx_ui_tests tests/test_ui_navigation.cpp)
    target_link_libraries(7ziplx_ui_tests PRIVATE 7ziplx_ui Qt6::Test)
    add_test(NAME ui_navigation COMMAND 7ziplx_ui_tests)
    set_tests_properties(ui_navigation PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0:halt_on_error=1"
      TIMEOUT 300)

    add_executable(7ziplx_mainwindow_tests tests/test_mainwindow_actions.cpp)
    target_link_libraries(7ziplx_mainwindow_tests PRIVATE 7ziplx_ui Qt6::Test)
    target_compile_definitions(7ziplx_mainwindow_tests PRIVATE SEVENZIPLX_BINARY="$<TARGET_FILE:7ziplx>"
                               SEVENZIPLX_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(7ziplx_mainwindow_tests 7ziplx)
    # The slowest suite, in parts that ctest -j runs at the same time.
    foreach(_shard RANGE 1 4)
      add_test(NAME mainwindow_actions_${_shard} COMMAND 7ziplx_mainwindow_tests)
      set_tests_properties(mainwindow_actions_${_shard} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;SEVENZIPLX_TEST_SHARD=${_shard}/4"
        TIMEOUT 300)
    endforeach()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
      set(_native)
      if(SEVENZIPLX_HAVE_NAUTILUS)
        pkg_check_modules(GMODULE REQUIRED IMPORTED_TARGET gmodule-2.0)
        add_executable(nautilus_extension_host tests/nautilus_extension_host.c)
        target_link_libraries(nautilus_extension_host PRIVATE PkgConfig::NAUTILUS PkgConfig::GMODULE)
        set(_native $<TARGET_FILE:nautilus_extension_host> $<TARGET_FILE:7ziplx-nautilus>)
      endif()
      add_test(NAME nautilus_extension
               COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_nautilus_extension.py
                       ${CMAKE_CURRENT_SOURCE_DIR}/packaging/nautilus/7ziplx.py ${_native})
    endif()
  else()
    message(STATUS "Qt6::Test not found; 7zipLX tests are disabled")
  endif()
endif()

include(GNUInstallDirs)
install(TARGETS 7ziplx RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS 7zcore LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
if(SEVENZIP_EXTERNAL_CODECS)
  install(FILES "${SEVENZIP_PLUGIN}" DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(FILES packaging/7ziplx.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# File manager context menus.  The files in servicemenus/, nemo-actions/ and
# file-manager-actions/ are written by "7ziplx --export-menus packaging".  What
# belongs in the home folder (the GNOME desktop's scripts, Thunar's actions) is
# installed by 7zipLX itself; see src/app/FileManagerMenus.h.
if(SEVENZIPLX_HAVE_NAUTILUS)
  install(TARGETS 7ziplx-nautilus LIBRARY
          DESTINATION ${CMAKE_INSTALL_LIBDIR}/nautilus/extensions-4)
endif()
install(FILES packaging/nautilus/7ziplx.py
        DESTINATION ${CMAKE_INSTALL_DATADIR}/nautilus-python/extensions)
install(FILES packaging/servicemenus/7ziplx-archive.desktop
              packaging/servicemenus/7ziplx-compress.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/kio/servicemenus)
file(GLOB SEVENZIPLX_NEMO_ACTIONS ${CMAKE_CURRENT_SOURCE_DIR}/packaging/nemo-actions/*.nemo_action)
install(FILES ${SEVENZIPLX_NEMO_ACTIONS} DESTINATION ${CMAKE_INSTALL_DATADIR}/nemo/actions)
file(GLOB SEVENZIPLX_FMA_ACTIONS ${CMAKE_CURRENT_SOURCE_DIR}/packaging/file-manager-actions/*.desktop)
install(FILES ${SEVENZIPLX_FMA_ACTIONS} DESTINATION ${CMAKE_INSTALL_DATADIR}/file-manager/actions)
install(PROGRAMS scripts/install-file-manager-actions.sh
                 scripts/update-translations.sh
        DESTINATION ${CMAKE_INSTALL_DATADIR}/7ziplx)
install(FILES packaging/io.github.claudiujitea.7zipLX.appdata.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES NOTICE.md README.md docs/USER-GUIDE.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
# README links docs/screenshots/...; USER-GUIDE links screenshots/... Both are
# installed at the documentation root, so provide both relative paths.
install(DIRECTORY docs/screenshots/ DESTINATION ${CMAKE_INSTALL_DOCDIR}/docs/screenshots)
install(DIRECTORY docs/screenshots/ DESTINATION ${CMAKE_INSTALL_DOCDIR}/screenshots)
install(FILES packaging/7ziplx.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
install(DIRECTORY resources/translations/ DESTINATION ${CMAKE_INSTALL_DATADIR}/7ziplx/translations)
install(FILES LICENSES/7zip-License.txt DESTINATION ${CMAKE_INSTALL_DOCDIR} RENAME 7zip-License.txt)
install(FILES LICENSES/7zip-unRarLicense.txt DESTINATION ${CMAKE_INSTALL_DOCDIR} RENAME 7zip-unRarLicense.txt)
foreach(_size 16 24 32 48 64 128 256)
  install(FILES resources/icons/7ziplx-${_size}.png
          DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps
          RENAME 7ziplx.png)
endforeach()
set_target_properties(7ziplx PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
