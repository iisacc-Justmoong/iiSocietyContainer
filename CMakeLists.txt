cmake_minimum_required(VERSION 3.24)
project(iiSocietyContainer VERSION 0.16.2 LANGUAGES CXX)
include(./cmake/ModuleImports.cmake)
# File creation is owned by iiFileProvider.
find_package(iiFileProviderNative 0.7 CONFIG REQUIRED HINTS "$ENV{IIFILEPROVIDER_PREFIX}" "$ENV{HOME}/.local/SDK/iiFileProvider")





if(APPLE)
    enable_language(OBJCXX)
endif()

if(PROJECT_IS_TOP_LEVEL AND CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    if(DEFINED ENV{HOME})
        set(_user_home "$ENV{HOME}")
    elseif(DEFINED ENV{USERPROFILE})
        set(_user_home "$ENV{USERPROFILE}")
    else()
        message(FATAL_ERROR "Set CMAKE_INSTALL_PREFIX explicitly: no user home is available")
    endif()
    set(CMAKE_INSTALL_PREFIX "${_user_home}/.local/SDK/iiSocietyContainer" CACHE PATH "Install prefix" FORCE)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
# Publish the native host before any SDK files. If an unprovisioned build
# would downgrade an existing FSKit installation, fail before changing it.
if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_native_directory "${CMAKE_CURRENT_BINARY_DIR}/native")
    set(_native_app "${_native_directory}/Society.app")
    configure_file(cmake/InstallNativeBundle.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/InstallNativeBundle.cmake" @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/InstallNativeBundle.cmake" COMPONENT Native)
endif()
option(IISOCIETYCONTAINER_BUILD_EXAMPLES "Build demonstration applications" OFF)
if(BUILD_TESTING)
    if(NOT CMAKE_CROSSCOMPILING)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(_society_test_runner "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/resource_runner.py" auto "${CMAKE_CURRENT_SOURCE_DIR}/resources")
        add_test(NAME iiSocietyContainer.resource_workspace COMMAND ${_society_test_runner}
            "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resource_runner.py")
        add_test(NAME iiSocietyContainer.mobile_module_imports COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/mobile_storage_module_imports.py")
    endif()
    add_test(NAME iiSocietyContainer.source_layout COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/source_layout.cmake")
    if(NOT IISOCIETYCONTAINER_BUILD_EXAMPLES)
        add_test(NAME iiSocietyContainer.default_targets COMMAND "${CMAKE_COMMAND}"
            "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/default_targets.cmake")
    endif()
endif()
find_package(Threads REQUIRED)
find_package(iiFileProviderTemporary CONFIG REQUIRED)

set(_library_type SHARED)
# Native interfaces remain shared. iOS Qt adapters join the application's
# static Qt runtime instead of each embedding an independent copy.
set(_qt_library_type ${_library_type})
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(_qt_library_type STATIC)
endif()
if(EMSCRIPTEN)
    set_property(GLOBAL PROPERTY TARGET_SUPPORTS_SHARED_LIBS TRUE)
endif()

include(cmake/NativeTargets.cmake)
option(IISOCIETYCONTAINER_BUILD_QT "Build the Qt storage adapters and platform integration" ON)
if(NOT IISOCIETYCONTAINER_BUILD_QT)
    include(cmake/NativeBuild.cmake)
    return()
endif()
find_package(Qt6 6.8.3 EXACT REQUIRED COMPONENTS Core)
find_package(iiFileProvider 0.7.1 CONFIG REQUIRED HINTS "$ENV{IIFILEPROVIDER_PREFIX}" "$ENV{HOME}/.local/SDK/iiFileProvider")
find_package(iiJob 0.1 CONFIG REQUIRED HINTS "$ENV{HOME}/.local/SDK/iiJob")

add_library(iiSocietyContainer ${_qt_library_type} iiSocietyContainer.h iiSocietyContainer.cpp Container.h Container.cpp DiskImage.h
        iiSocietyContainerExport.h
        SocietyDrive.h SocietyDrive.cpp
        FilesView.h FilesView.cpp
        FileDirectory.h FileDirectory.cpp FilesLayout.h FilesLayout.cpp
        FileOperations.h FileOperations.cpp src/DeletedOrigins.h src/DeletedOrigins.cpp src/ExclusiveRename.h src/ExclusiveRename.cpp
        src/AssetCompanions.h src/AssetCompanions.cpp
        src/AssetTransfer.h src/AssetTransfer.cpp
        src/CompanionRecovery.h src/CompanionRecovery.cpp
        src/LegacyClassificationMigration.h src/LegacyClassificationMigration.cpp
        PhotosLayout.h PhotosLayout.cpp
        SharedStorage.h SharedStorage.cpp StorageMap.h StorageMap.cpp StorageDirectoryModel.h StorageDirectoryModel.cpp
        ManagedStorage.cpp
        StorageModelCatalog.h StorageModelCatalog.cpp
        ModelType.h ModelType.cpp ModelClassifier.h ModelClassifier.cpp ModelStore.h ModelStore.cpp
        src/Models/ModelCompanionNames.h src/Models/DirectoryBackground.h
        src/Models/ModelImportService.h src/Models/ModelImportService.cpp src/Models/ModelImportSource.h
        src/Models/ModelImportHistory.cpp src/Models/ContainerJobStorage.h src/Models/ContainerJobStorage.cpp
        src/Operations/FileJobService.h src/Operations/FileJobService.cpp
        ModelLayout.h ModelLayout.cpp
        src/Store/AssetLibrary/iiGE.cpp
        src/Store/AssetLibrary/iiGE.h
        src/Store/AssetLibrary/iiSC.cpp
        src/Store/AssetLibrary/iiSC.h
        src/Store/AssetLibrary/iiCharacter.cpp
        src/Store/AssetLibrary/iiCharacter.h
        src/Store/AssetLibrary/iiCostume.cpp
        src/Store/AssetLibrary/iiCostume.h
        src/Store/AssetLibrary/iiProp.cpp
        src/Store/AssetLibrary/iiProp.h
        src/Store/AssetLibrary/iiScene.cpp
        src/Store/AssetLibrary/iiScene.h
        src/Store/AssetLibrary/iiInstance.cpp
        src/Store/AssetLibrary/iiInstance.h
        src/Store/Models/iiDiffusion.cpp
        src/Store/Models/iiDiffusion.h
        src/Store/Models/iiLLM.cpp
        src/Store/Models/iiLLM.h
        src/Intergration/CloudIntergration.cpp
        src/Intergration/CloudIntergration.h
        src/Cache/StorageHash.cpp
        src/Cache/StorageHash.h
        src/Cache/Recent.cpp
        src/Cache/Recent.h
        src/Intergration/DeviceIntergration.cpp
        src/Intergration/DeviceIntergration.h
        src/Store/StoreSection.cpp
        src/Store/StoreSection.h)
target_sources(iiSocietyContainer PRIVATE src/Storage/ApplicationStorage.h src/Storage/ApplicationStorage.cpp)
install(FILES src/Storage/ApplicationStorage.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
add_library(iiSocietyContainer::iiSocietyContainer ALIAS iiSocietyContainer)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND _qt_library_type STREQUAL "SHARED")
    set_target_properties(iiSocietyContainer PROPERTIES FRAMEWORK TRUE
        MACOSX_FRAMEWORK_IDENTIFIER "com.iisacc.iiSocietyContainer")
elseif(EMSCRIPTEN)
    target_compile_options(iiSocietyContainer PRIVATE -fPIC)
    target_link_options(iiSocietyContainer PRIVATE -sSIDE_MODULE=1)
endif()
if(ANDROID)
    target_sources(iiSocietyContainer PRIVATE platform/android/AndroidStorage.cpp platform/android/AndroidStorage.h)
endif()
if(APPLE)
    target_sources(iiSocietyContainer PRIVATE platform/apple/SharedStorageLocation.mm
        platform/apple/CanonicalGroupRoot.cpp platform/apple/CanonicalGroupRoot.h)
    target_link_libraries(iiSocietyContainer PRIVATE "-framework Foundation" "-framework Security")
    set_source_files_properties(platform/apple/SharedStorageLocation.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(iiSocietyContainer PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON)
endif()
target_compile_features(iiSocietyContainer PUBLIC cxx_std_23)
if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_sources(iiSocietyContainer PRIVATE platform/macos/DiskImage.mm)
    target_link_libraries(iiSocietyContainer PRIVATE "-framework Foundation")
    set_source_files_properties(platform/macos/DiskImage.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(iiSocietyContainer PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON)
else()
    target_sources(iiSocietyContainer PRIVATE platform/desktop/DiskImageUnsupported.cpp)
endif()
target_compile_definitions(iiSocietyContainer PRIVATE IISOCIETYCONTAINER_BUILDING_LIBRARY)
target_link_libraries(iiSocietyContainer PUBLIC Qt6::Core iiSocietyContainer::FileTree iiSocietyContainer::Maintenance)
target_link_libraries(iiSocietyContainer PUBLIC iiFileProvider::iiFileProvider PRIVATE iiFileProvider::Native iiFileProvider::Temporary)
target_link_libraries(iiSocietyContainer PRIVATE iiJob::iiJob)
target_include_directories(iiSocietyContainer PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(iiSocietyContainer PROPERTIES
    AUTOMOC ON
    CXX_EXTENSIONS OFF
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    INSTALL_RPATH_USE_LINK_PATH TRUE
)

option(IISOCIETYCONTAINER_BUILD_GUI "Build asynchronous file actions and platform sharing" ON)
qt_extract_metatypes(iiSocietyContainer OUTPUT_FILES society_core_metatypes)
get_filename_component(society_core_metatypes_name "${society_core_metatypes}" NAME)
install(FILES "${society_core_metatypes}" DESTINATION "${CMAKE_INSTALL_LIBDIR}/metatypes")
target_sources(iiSocietyContainer INTERFACE
    "$<INSTALL_INTERFACE:$<$<BOOL:$<TARGET_PROPERTY:QT_CONSUMES_METATYPES>>:$<INSTALL_PREFIX>/${CMAKE_INSTALL_LIBDIR}/metatypes/${society_core_metatypes_name}>>")
if(IISOCIETYCONTAINER_BUILD_GUI OR NOT CMAKE_CROSSCOMPILING)
    find_package(iiSDKCore 0.20 CONFIG REQUIRED COMPONENTS Runtime)
endif()
if(IISOCIETYCONTAINER_BUILD_GUI)
    find_package(Qt6 6.8.3 EXACT REQUIRED COMPONENTS Gui Concurrent Quick)
    # Qt 6.8 still advertises AGL, which recent macOS SDKs have removed.
    if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
        foreach(qt_gui_dependency WrapOpenGL::WrapOpenGL Qt6::Gui)
            foreach(link_property INTERFACE_LINK_LIBRARIES INTERFACE_LINK_OPTIONS)
                get_target_property(gui_links ${qt_gui_dependency} ${link_property})
                if(gui_links)
                    list(FILTER gui_links EXCLUDE REGEX "(^|[ /])AGL($|[ /.])|AGL\\.framework")
                    set_target_properties(${qt_gui_dependency} PROPERTIES ${link_property} "${gui_links}")
                endif()
            endforeach()
        endforeach()
    endif()
    add_library(iiSocietyContainerSharing ${_qt_library_type} FileActions.h FileActions.cpp)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND _qt_library_type STREQUAL "SHARED")
        set_target_properties(iiSocietyContainerSharing PROPERTIES FRAMEWORK TRUE
            MACOSX_FRAMEWORK_IDENTIFIER "com.iisacc.iiSocietyContainerSharing")
    elseif(EMSCRIPTEN)
        target_compile_options(iiSocietyContainerSharing PRIVATE -fPIC)
        target_link_options(iiSocietyContainerSharing PRIVATE -sSIDE_MODULE=1)
    endif()
    add_library(iiSocietyContainer::Sharing ALIAS iiSocietyContainerSharing)
    target_compile_features(iiSocietyContainerSharing PUBLIC cxx_std_23)
    target_compile_definitions(iiSocietyContainerSharing PRIVATE IISOCIETYCONTAINER_SHARING_BUILD)
    target_link_libraries(iiSocietyContainerSharing PUBLIC iiSocietyContainer Qt6::Gui PRIVATE Qt6::Concurrent)
    set_target_properties(iiSocietyContainerSharing PROPERTIES AUTOMOC ON EXPORT_NAME Sharing
        VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR} CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES INSTALL_RPATH_USE_LINK_PATH TRUE)
    qt_extract_metatypes(iiSocietyContainerSharing OUTPUT_FILES society_sharing_metatypes)
    get_filename_component(society_sharing_metatypes_name "${society_sharing_metatypes}" NAME)
    install(FILES "${society_sharing_metatypes}" DESTINATION "${CMAKE_INSTALL_LIBDIR}/metatypes")
    target_sources(iiSocietyContainerSharing INTERFACE
        "$<INSTALL_INTERFACE:$<$<BOOL:$<TARGET_PROPERTY:QT_CONSUMES_METATYPES>>:$<INSTALL_PREFIX>/${CMAKE_INSTALL_LIBDIR}/metatypes/${society_sharing_metatypes_name}>>")
    install(TARGETS iiSocietyContainerSharing EXPORT iiSocietyContainerTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} FRAMEWORK DESTINATION ${CMAKE_INSTALL_LIBDIR})
    foreach(_header DashboardFiles PreviewCache SocietyApplication)
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/include/iiSocietyContainer/${_header}.h"
            CONTENT "#pragma once\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/Gui/${_header}.h\"\n")
    endforeach()
    add_library(iiSocietyContainerGui ${_qt_library_type}
        src/Gui/PreviewCache.h src/Gui/PreviewCache.cpp
        src/Gui/DashboardFiles.h src/Gui/DashboardFiles.cpp
        src/Gui/SocietyApplication.h src/Gui/SocietyApplication.cpp)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND _qt_library_type STREQUAL "SHARED")
        set_target_properties(iiSocietyContainerGui PROPERTIES FRAMEWORK TRUE
            MACOSX_FRAMEWORK_IDENTIFIER "com.iisacc.iiSocietyContainerGui")
    elseif(EMSCRIPTEN)
        target_compile_options(iiSocietyContainerGui PRIVATE -fPIC)
        target_link_options(iiSocietyContainerGui PRIVATE -sSIDE_MODULE=1)
    endif()
    add_library(iiSocietyContainer::Gui ALIAS iiSocietyContainerGui)
    target_compile_features(iiSocietyContainerGui PUBLIC cxx_std_23)
    target_include_directories(iiSocietyContainerGui PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>")
    target_compile_definitions(iiSocietyContainerGui PRIVATE IISOCIETYCONTAINER_GUI_BUILD)
    target_link_libraries(iiSocietyContainerGui PUBLIC iiSocietyContainerSharing Qt6::Quick
        PRIVATE iiSDKCore::Runtime Qt6::Concurrent iiFileProvider::iiFileProvider iiFileProvider::Native)
    if(APPLE AND _qt_library_type STREQUAL "SHARED")
        target_link_options(iiSocietyContainerGui PRIVATE
            "LINKER:-reexport_library,$<TARGET_FILE:iiSocietyContainerSharing>")
    endif()
    set_target_properties(iiSocietyContainerGui PROPERTIES AUTOMOC ON EXPORT_NAME Gui
        VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR} CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES INSTALL_RPATH_USE_LINK_PATH TRUE)
    qt_extract_metatypes(iiSocietyContainerGui OUTPUT_FILES society_gui_metatypes)
    get_filename_component(society_gui_metatypes_name "${society_gui_metatypes}" NAME)
    install(FILES "${society_gui_metatypes}" DESTINATION "${CMAKE_INSTALL_LIBDIR}/metatypes")
    target_sources(iiSocietyContainerGui INTERFACE
        "$<INSTALL_INTERFACE:$<$<BOOL:$<TARGET_PROPERTY:QT_CONSUMES_METATYPES>>:$<INSTALL_PREFIX>/${CMAKE_INSTALL_LIBDIR}/metatypes/${society_gui_metatypes_name}>>")
    if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
        target_sources(iiSocietyContainerSharing PRIVATE platform/macos/FileSharing.mm)
        target_link_libraries(iiSocietyContainerSharing PRIVATE "-framework AppKit")
        set_source_files_properties(platform/macos/FileSharing.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    endif()
    install(TARGETS iiSocietyContainerGui EXPORT iiSocietyContainerTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} FRAMEWORK DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES FileActions.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(FILES src/Gui/DashboardFiles.h src/Gui/SocietyApplication.h src/Gui/PreviewCache.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiSocietyContainer)
endif()

if(NOT CMAKE_CROSSCOMPILING)
    add_executable(iiSocietyContainerMaintenanceTool tools/maintenance.cpp)
    target_link_libraries(iiSocietyContainerMaintenanceTool PRIVATE iiSocietyContainer::Maintenance iiSDKCore::Runtime)
    set_target_properties(iiSocietyContainerMaintenanceTool PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
    if(APPLE)
        set_property(TARGET iiSocietyContainerMaintenanceTool PROPERTY INSTALL_RPATH "@executable_path/../${CMAKE_INSTALL_LIBDIR}")
    elseif(UNIX)
        set_property(TARGET iiSocietyContainerMaintenanceTool PROPERTY INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    endif()
    add_executable(iiSocietyContainerDriveTool tools/drive.cpp)
    target_link_libraries(iiSocietyContainerDriveTool PRIVATE iiSocietyContainer::iiSocietyContainer)
    set_target_properties(iiSocietyContainerDriveTool PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
    if(APPLE)
        set_property(TARGET iiSocietyContainerDriveTool PROPERTY INSTALL_RPATH "@executable_path/../${CMAKE_INSTALL_LIBDIR}")
    elseif(UNIX)
        set_property(TARGET iiSocietyContainerDriveTool PROPERTY INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    endif()
endif()

set(IISOCIETYCONTAINER_HAS_DESKTOP_MOUNT OFF)
if(WIN32 OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID))
    find_package(Qt6 6.8.3 EXACT REQUIRED COMPONENTS Network)
    add_executable(iiSocietyContainerMount platform/desktop/MountDaemon.cpp platform/desktop/NativeMount.h)
    target_include_directories(iiSocietyContainerMount PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(iiSocietyContainerMount PRIVATE iiSocietyContainer::iiSocietyContainer Qt6::Network)
    set_target_properties(iiSocietyContainerMount PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
    if(WIN32)
        list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
        find_package(Dokan REQUIRED)
        target_sources(iiSocietyContainerMount PRIVATE platform/windows/DokanMount.cpp)
        target_link_libraries(iiSocietyContainerMount PRIVATE Dokan::Dokan)
        if(Dokan_RUNTIME_LIBRARY)
            add_custom_command(TARGET iiSocietyContainerMount POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${Dokan_RUNTIME_LIBRARY}" "$<TARGET_FILE_DIR:iiSocietyContainerMount>/dokan2.dll" VERBATIM)
            install(FILES "${Dokan_RUNTIME_LIBRARY}" DESTINATION ${CMAKE_INSTALL_BINDIR})
            if(Dokan_LICENSE_FILE)
                install(FILES "${Dokan_LICENSE_FILE}" DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME LICENSE-Dokan.txt)
            endif()
        else()
            message(WARNING "dokan2.dll is not in Dokan_ROOT; deployment requires the installed Dokan 2 runtime")
        endif()
        target_compile_definitions(iiSocietyContainerMount PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(FUSE3 REQUIRED IMPORTED_TARGET fuse3>=3.10)
        find_package(Threads REQUIRED)
        target_sources(iiSocietyContainerMount PRIVATE platform/linux/FuseMount.cpp)
        target_link_libraries(iiSocietyContainerMount PRIVATE PkgConfig::FUSE3 Threads::Threads)
        target_compile_definitions(iiSocietyContainerMount PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
        set_property(TARGET iiSocietyContainerMount PROPERTY INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    endif()
    set(IISOCIETYCONTAINER_HAS_DESKTOP_MOUNT ON)
    install(TARGETS iiSocietyContainerMount RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_package(iiFileProviderSwift 0.7 CONFIG REQUIRED)
    set(IISOCIETYCONTAINER_SIGNING_IDENTITY "-" CACHE STRING "Identity used to sign the macOS File Provider; '-' is an ad hoc development build")
    set(IISOCIETYCONTAINER_FSKIT_TEAM "" CACHE STRING "Apple developer team for the FSKit module and macOS 27 public mount host")
    option(IISOCIETYCONTAINER_FSKIT_OFFLINE "Use existing local provisioning profiles without developer portal updates" ON)
    file(GLOB _filesystem_sources CONFIGURE_DEPENDS "platform/macos/FSKit/*.swift")
    set(_native_directory "${CMAKE_CURRENT_BINARY_DIR}/native")
    set(_native_app "${_native_directory}/Society.app")
    set(_native_outputs "${_native_app}/Contents/MacOS/SocietyContainerDrive")
    set(_native_arguments)
    if(IISOCIETYCONTAINER_FSKIT_OFFLINE)
        list(APPEND _native_arguments --offline-provisioning)
    endif()
    if(BUILD_TESTING)
        list(APPEND _native_outputs "${_native_directory}/LocalDriveStoreTests" "${_native_directory}/FilesDriveStoreTests" "${_native_directory}/SharedDriveLocationTests" "${_native_directory}/DirectoryMountTests" "${_native_directory}/FSKitStatTests" "${_native_directory}/FSKitMetadataTests" "${_native_directory}/FSKitIOTests" "${_native_directory}/FSKitDirectoryTests" "${_native_directory}/FSKitRootTests")
        list(APPEND _native_arguments --tests)
    endif()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/native-settings.txt"
        CONTENT "${IISOCIETYCONTAINER_SIGNING_IDENTITY}\n${PROJECT_VERSION}\n${BUILD_TESTING}\n${IISOCIETYCONTAINER_FSKIT_TEAM}\n${IISOCIETYCONTAINER_FSKIT_OFFLINE}\n")
    add_custom_command(OUTPUT ${_native_outputs}
        COMMAND ${CMAKE_COMMAND} -E env "IIFILEPROVIDER_SWIFT_SOURCE=${iiFileProviderSwift_SOURCE}"
            ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/platform/macos/build_native.py"
            --output "${_native_directory}" --catalog-tool $<TARGET_FILE:iiSocietyContainerDriveTool>
            --sign "${IISOCIETYCONTAINER_SIGNING_IDENTITY}" --version "${PROJECT_VERSION}"
            --fskit-team "${IISOCIETYCONTAINER_FSKIT_TEAM}" ${_native_arguments}
        DEPENDS iiSocietyContainerDriveTool "${CMAKE_CURRENT_BINARY_DIR}/native-settings.txt" "${iiFileProviderSwift_SOURCE}"
            platform/macos/build_native.py platform/apple/LocalDriveStore.swift
            platform/apple/FileProviderExtension.swift platform/macos/DriveHost.swift
            platform/macos/LocalDriveStoreTests.swift platform/macos/FSKitStatTests.swift platform/macos/FSKitMetadataTests.swift platform/macos/FSKitRootTests.swift
            platform/macos/FSKitIOTests.swift platform/macos/FSKitDirectoryTests.swift platform/apple/FilesDriveStore.swift
            platform/macos/FilesDriveStoreTests.swift platform/apple/SharedDriveLocation.swift
            platform/apple/SharedDriveLocationTests.swift platform/apple/Sections.json
            platform/macos/DirectoryMount.swift platform/macos/DirectoryMountTests.swift ${_filesystem_sources}
            platform/macos/FSKit/Info.plist platform/macos/FSKit/SocietyDriveFS.entitlements
        VERBATIM
    )
    add_custom_target(iiSocietyContainerNative ALL DEPENDS ${_native_outputs})
    if(BUILD_TESTING)
        add_test(NAME iiSocietyContainer.native_bundle_install COMMAND ${_society_test_runner}
            "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_native_bundle_install.py")
        if(NOT IISOCIETYCONTAINER_FSKIT_TEAM)
            add_test(NAME iiSocietyContainer.native_bundle_full_install_safety COMMAND ${_society_test_runner}
                "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_native_install_order.py"
                "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_COMMAND}")
        endif()
        add_test(NAME iiSocietyContainer.native_bundle_staged_install COMMAND ${_society_test_runner}
            "${CMAKE_COMMAND}" --install "${CMAKE_CURRENT_BINARY_DIR}" --prefix @WORK@/prefix --component Native)
        add_test(NAME iiSocietyContainer.native_mount_location COMMAND ${_society_test_runner}
            "${_native_directory}/DirectoryMountTests" @WORK@)
        add_test(NAME iiSocietyContainer.native_files_root COMMAND ${_society_test_runner}
            "${_native_directory}/FSKitRootTests" @WORK@)
        add_test(NAME iiSocietyContainer.native_metadata COMMAND "${_native_directory}/FSKitMetadataTests"
            "${CMAKE_CURRENT_BINARY_DIR}")
        add_test(NAME iiSocietyContainer.native_io COMMAND "${_native_directory}/FSKitIOTests"
            "${CMAKE_CURRENT_BINARY_DIR}")
        add_test(NAME iiSocietyContainer.native_directory COMMAND "${_native_directory}/FSKitDirectoryTests"
            "${CMAKE_CURRENT_BINARY_DIR}")
        add_test(NAME iiSocietyContainer.native_allocation COMMAND "${_native_directory}/FSKitStatTests"
            "${CMAKE_CURRENT_BINARY_DIR}")
        add_test(NAME iiSocietyContainer.directory_migration COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_directory_migration.py")
        set_tests_properties(iiSocietyContainer.directory_migration PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
        add_test(NAME iiSocietyContainer.shared_location COMMAND "${_native_directory}/SharedDriveLocationTests"
            "${_native_directory}" $<TARGET_FILE:iiSocietyContainerDriveTool>)
        add_test(NAME iiSocietyContainer.ios_package_contract COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/ios_package.py" --platform "${CMAKE_CURRENT_SOURCE_DIR}/platform"
            --catalog-tool $<TARGET_FILE:iiSocietyContainerDriveTool> --build "${CMAKE_CURRENT_BINARY_DIR}"
            --file-provider "${iiFileProviderSwift_DIR}")
        add_test(NAME iiSocietyContainer.native_store COMMAND "${_native_directory}/LocalDriveStoreTests"
            "${_native_directory}" $<TARGET_FILE:iiSocietyContainerDriveTool>)
        add_test(NAME iiSocietyContainer.native_files COMMAND ${_society_test_runner}
            "${_native_directory}/FilesDriveStoreTests" @WORK@ $<TARGET_FILE:iiSocietyContainerDriveTool>)
        # Compile the App Group bridge against host Catalyst Foundation. This
        # catches Objective-C++/Qt API errors without claiming an iOS device build.
        execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
            OUTPUT_VARIABLE society_host_sdk OUTPUT_STRIP_TRAILING_WHITESPACE)
        set(society_ios_support "${society_host_sdk}/System/iOSSupport")
        if(EXISTS "${society_ios_support}/System/Library/Frameworks")
            get_target_property(society_core_includes Qt6::Core INTERFACE_INCLUDE_DIRECTORIES)
            set(society_bridge_include_args)
            foreach(directory IN LISTS society_core_includes)
                list(APPEND society_bridge_include_args "-I${directory}")
            endforeach()
            get_filename_component(society_qt_frameworks "${Qt6_DIR}/../.." ABSOLUTE)
            add_test(NAME iiSocietyContainer.ios_storage_bridge COMMAND "${CMAKE_CXX_COMPILER}"
                -fsyntax-only -std=c++20 -fobjc-arc
                -target "${CMAKE_SYSTEM_PROCESSOR}-apple-ios16.0-macabi"
                -isysroot "${society_host_sdk}"
                -iframework "${society_ios_support}/System/Library/Frameworks"
                -isystem "${society_ios_support}/usr/include"
                -iframework "${society_qt_frameworks}" ${society_bridge_include_args}
                "${CMAKE_CURRENT_SOURCE_DIR}/platform/apple/SharedStorageLocation.mm")
        endif()
    endif()
endif()

if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    add_executable(iiSocietyContainerMaintenanceTests tests/maintenance.cpp)
    target_link_libraries(iiSocietyContainerMaintenanceTests PRIVATE iiSocietyContainer::Maintenance iiFileProvider::Temporary iiFileProvider::Native)
    add_test(NAME iiSocietyContainer.maintenance COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerMaintenanceTests> @WORK@)
    set_tests_properties(iiSocietyContainer.maintenance PROPERTIES TIMEOUT 30)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME iiSocietyContainer.installed_package COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/installed_package.py" "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_COMMAND}")
    set_tests_properties(iiSocietyContainer.installed_package PROPERTIES TIMEOUT 180)
    add_test(NAME iiSocietyContainer.maintenance_cli COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/maintenance_cli.py" $<TARGET_FILE:iiSocietyContainerMaintenanceTool>
        "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME iiSocietyContainer.provider_layout_cli COMMAND ${_society_test_runner}
        "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/provider_layout_cli.py"
        $<TARGET_FILE:iiSocietyContainerDriveTool> @WORK@)
    set_tests_properties(iiSocietyContainer.maintenance_cli PROPERTIES TIMEOUT 30)
    set(IISOCIETYCONTAINER_ANDROID_PLATFORM_JAR "" CACHE FILEPATH "Android SDK android.jar for host Java contract tests")
    set(IISOCIETYCONTAINER_PROVIDER_JAVA_SOURCE "" CACHE PATH "iiFileProvider Android Java source directory for host contract tests")
    if(EXISTS "${IISOCIETYCONTAINER_ANDROID_PLATFORM_JAR}" AND IS_DIRECTORY "${IISOCIETYCONTAINER_PROVIDER_JAVA_SOURCE}")
        find_package(Java REQUIRED COMPONENTS Runtime Development)
        add_test(NAME iiSocietyContainer.android_presentation_names COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/android_presentation.py" "${CMAKE_CURRENT_SOURCE_DIR}"
            "${IISOCIETYCONTAINER_PROVIDER_JAVA_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}"
            "${IISOCIETYCONTAINER_ANDROID_PLATFORM_JAR}" "${Java_JAVAC_EXECUTABLE}" "${Java_JAVA_EXECUTABLE}")
        set_tests_properties(iiSocietyContainer.android_presentation_names PROPERTIES TIMEOUT 60)
    endif()
    add_test(NAME iiSocietyContainer.drive_cli COMMAND ${_society_test_runner} "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/drive_cli.py" $<TARGET_FILE:iiSocietyContainerDriveTool>
        @WORK@)
    add_test(NAME iiSocietyContainer.model_cache_python COMMAND ${_society_test_runner}
        "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/model_cache_python.py"
        $<TARGET_FILE:iiSocietyContainerDriveTool> "${CMAKE_CURRENT_SOURCE_DIR}/src/Cache" @WORK@)
    set_tests_properties(iiSocietyContainer.drive_cli PROPERTIES TIMEOUT 30
        ENVIRONMENT_MODIFICATION "DYLD_LIBRARY_PATH=unset:;DYLD_FRAMEWORK_PATH=unset:;DYLD_FALLBACK_LIBRARY_PATH=unset:")
    add_executable(iiSocietyContainerDirectoryStorageTests tests/directory_storage.cpp)
    target_link_libraries(iiSocietyContainerDirectoryStorageTests PRIVATE iiSocietyContainer::FileTree)
    add_test(NAME iiSocietyContainer.directory_storage COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerDirectoryStorageTests> @WORK@)
    add_executable(iiSocietyContainerFileTreeTests tests/file_tree.cpp)
    target_link_libraries(iiSocietyContainerFileTreeTests PRIVATE iiSocietyContainer::FileTree)
    add_test(NAME iiSocietyContainer.file_tree COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerFileTreeTests> @WORK@)
    add_executable(iiSocietyContainerInventoryIndexTests tests/inventory_index.cpp)
    target_link_libraries(iiSocietyContainerInventoryIndexTests PRIVATE iiSocietyContainer::FileTree)
    add_test(NAME iiSocietyContainer.inventory_index COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerInventoryIndexTests> @WORK@)
    if(APPLE)
        # Compile the real inventory implementation with a provider opener
        # that fails. Its own SQLite connection must still support the complete
        # inventory contract without obtaining a foreign provider's handle.
        add_executable(iiSocietyContainerInventorySQLiteOwnershipTests
            tests/inventory_index.cpp tests/inventory_sqlite_provider_guard.cpp src/Index/InventoryIndex.cpp)
        target_compile_features(iiSocietyContainerInventorySQLiteOwnershipTests PRIVATE cxx_std_23)
        target_link_libraries(iiSocietyContainerInventorySQLiteOwnershipTests PRIVATE
            iiSocietyContainer::FileTree SQLite3::SQLite3)
        add_test(NAME iiSocietyContainer.inventory_sqlite_ownership COMMAND ${_society_test_runner}
            $<TARGET_FILE:iiSocietyContainerInventorySQLiteOwnershipTests> @WORK@)
        add_test(NAME iiSocietyContainer.inventory_sqlite_symbols COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_inventory_sqlite_owner.py"
            "${CMAKE_NM}" "$<TARGET_FILE:iiSocietyContainerFileTree>")
    endif()
    find_package(Qt6 6.8.3 EXACT REQUIRED COMPONENTS Concurrent)
    add_executable(iiSocietyContainerFileOperationsTests tests/file_operations.cpp src/ExclusiveRename.cpp src/AssetTransfer.cpp src/DeletedOrigins.cpp)
    target_link_libraries(iiSocietyContainerFileOperationsTests PRIVATE iiSocietyContainer::iiSocietyContainer)
    set_target_properties(iiSocietyContainerFileOperationsTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.file_operations COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerFileOperationsTests>)
    add_test(NAME iiSocietyContainer.file_operations_safe COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerFileOperationsTests> nativeRenameNeverReplacesAnExistingItem)
    add_test(NAME iiSocietyContainer.file_operations_directory_metadata COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerFileOperationsTests> directoryOwnedAssetsFollowFileOperations)
    set_tests_properties(iiSocietyContainer.file_operations iiSocietyContainer.file_operations_safe PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME iiSocietyContainer.file_operations_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_file_operations.py")
    if(TARGET iiSocietyContainerGui)
        add_executable(iiSocietyContainerPreviewCacheTests tests/preview_cache.cpp)
        target_link_libraries(iiSocietyContainerPreviewCacheTests PRIVATE iiSocietyContainer::Gui)
        set_target_properties(iiSocietyContainerPreviewCacheTests PROPERTIES AUTOMOC ON)
        add_test(NAME iiSocietyContainer.preview_cache COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerPreviewCacheTests>)
        add_test(NAME iiSocietyContainer.preview_core_only COMMAND ${_society_test_runner}
            $<TARGET_FILE:iiSocietyContainerPreviewCacheTests> --core-only)
        set(_society_preview_cases
            nativeInformationCardDoesNotHideAnExistingLargeImageDecoder
            ordinaryFolderImagesHaveReadOnlyPreviewsWithoutACache
            previewOnlyUsesProviderMediaWithoutHashingTheOriginal
            embeddingPreservesTheThumbnailRequestKey
            externalAndRedirectedCachesAreNeverCreated
            persistentHitAndInvalidation
            asyncProviderRejectsAnOldRevisionAndSupportsCancellation
            concurrentRequestsAndCorruptCacheRecover)
        foreach(_preview_case IN LISTS _society_preview_cases)
            add_test(NAME iiSocietyContainer.preview_cache.${_preview_case} COMMAND ${_society_test_runner}
                $<TARGET_FILE:iiSocietyContainerPreviewCacheTests> ${_preview_case})
            set_tests_properties(iiSocietyContainer.preview_cache.${_preview_case} PROPERTIES
                TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
        endforeach()
    add_test(NAME iiSocietyContainer.preview_workers_exit COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerPreviewCacheTests> asyncProviderRejectsAnOldRevisionAndSupportsCancellation)
    set_tests_properties(iiSocietyContainer.preview_workers_exit PROPERTIES TIMEOUT 20 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
        set_tests_properties(iiSocietyContainer.preview_cache PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        add_test(NAME iiSocietyContainer.preview_cache_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_preview_cache.py")
        add_executable(iiSocietyContainerPreviewResponseLifetimeTests tests/preview_response_lifetime.cpp)
        target_link_libraries(iiSocietyContainerPreviewResponseLifetimeTests PRIVATE Qt6::Core)
        set_target_properties(iiSocietyContainerPreviewResponseLifetimeTests PROPERTIES AUTOMOC ON)
        add_test(NAME iiSocietyContainer.preview_response_lifetime COMMAND ${_society_test_runner}
            $<TARGET_FILE:iiSocietyContainerPreviewResponseLifetimeTests>)
        set_tests_properties(iiSocietyContainer.preview_response_lifetime PROPERTIES TIMEOUT 30)
        add_executable(iiSocietyContainerDashboardTests tests/dashboard.cpp)
        target_link_libraries(iiSocietyContainerDashboardTests PRIVATE iiSocietyContainer::Gui)
        set_target_properties(iiSocietyContainerDashboardTests PROPERTIES AUTOMOC ON)
        add_test(NAME iiSocietyContainer.dashboard COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerDashboardTests>)
        set_tests_properties(iiSocietyContainer.dashboard PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        add_test(NAME iiSocietyContainer.dashboard_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_dashboard.py")
        add_executable(iiSocietyContainerFileActionsTests tests/file_actions.cpp src/DeletedOrigins.cpp)
        target_link_libraries(iiSocietyContainerFileActionsTests PRIVATE iiSocietyContainer::Gui)
        set_target_properties(iiSocietyContainerFileActionsTests PROPERTIES AUTOMOC ON)
        add_test(NAME iiSocietyContainer.file_actions COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerFileActionsTests>)
        set_tests_properties(iiSocietyContainer.file_actions PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        foreach(_case IN ITEMS receiverFailuresPreserveTheAcceptedTarget renameChangesOnlyLetterCaseOnCaseInsensitiveStorage renameMovesModelPackagesAndKeepsTrackedChildren)
            add_test(NAME "iiSocietyContainer.file_actions.${_case}" COMMAND ${_society_test_runner}
                $<TARGET_FILE:iiSocietyContainerFileActionsTests> "${_case}")
            set_tests_properties("iiSocietyContainer.file_actions.${_case}" PROPERTIES
                TIMEOUT 60 SKIP_RETURN_CODE 77 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        endforeach()
        add_test(NAME iiSocietyContainer.file_actions_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_file_actions.py")
    endif()
    find_package(Qt6 6.8.3 EXACT REQUIRED COMPONENTS Network)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(iiSocietyContainerMountServiceTests platform/desktop/MountDaemon.cpp tests/mount_stub.cpp)
    target_include_directories(iiSocietyContainerMountServiceTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(iiSocietyContainerMountServiceTests PRIVATE iiSocietyContainer::iiSocietyContainer Qt6::Network)
    add_test(NAME iiSocietyContainer.mount_service COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/mount_service.py" $<TARGET_FILE:iiSocietyContainerDriveTool>
        $<TARGET_FILE:iiSocietyContainerMountServiceTests> "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(iiSocietyContainer.mount_service PROPERTIES TIMEOUT 60)

    add_executable(iiSocietyContainerHelloWorld tests/hello_world.cpp)
    target_link_libraries(iiSocietyContainerHelloWorld PRIVATE iiSocietyContainer::iiSocietyContainer)
    set_target_properties(iiSocietyContainerHelloWorld PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME iiSocietyContainer.hello_world COMMAND iiSocietyContainerHelloWorld)

    add_executable(iiSocietyContainerTests tests/society_container.cpp)
    target_link_libraries(iiSocietyContainerTests PRIVATE
        iiSocietyContainer::iiSocietyContainer)
    set_target_properties(iiSocietyContainerTests PROPERTIES AUTOMOC ON CXX_EXTENSIONS OFF)
    add_test(NAME iiSocietyContainer.directory_space COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerTests>)
    set_tests_properties(iiSocietyContainer.directory_space PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME iiSocietyContainer.directory_space_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_directory_space.py")

    add_executable(iiSocietyContainerDriveTests tests/society_drive.cpp)
    target_link_libraries(iiSocietyContainerDriveTests PRIVATE iiSocietyContainer::iiSocietyContainer)
    set_target_properties(iiSocietyContainerDriveTests PROPERTIES AUTOMOC ON CXX_EXTENSIONS OFF)
    add_test(NAME iiSocietyContainer.drive COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerDriveTests>)
    add_test(NAME iiSocietyContainer.drive_safe COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerDriveTests> rejectsInvalidManifestWithoutOverwritingIt)
    set_tests_properties(iiSocietyContainer.drive iiSocietyContainer.drive_safe PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME iiSocietyContainer.drive_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_drive.py")
    add_executable(iiSocietyContainerSharedStorageTests tests/shared_storage.cpp)
    add_executable(iiSocietyContainerLogicalStorageTests tests/logical_storage.cpp)
    add_executable(iiSocietyContainerCanonicalGroupRootTests tests/canonical_group_root.cpp
        platform/apple/CanonicalGroupRoot.cpp)
    target_link_libraries(iiSocietyContainerCanonicalGroupRootTests PRIVATE Qt6::Core)
    add_test(NAME iiSocietyContainer.canonical_group_root COMMAND ${_society_test_runner}
        $<TARGET_FILE:iiSocietyContainerCanonicalGroupRootTests>)
    if(IISOCIETYCONTAINER_BUILD_EXAMPLES)
        add_executable(iiSocietyContainerLogicalStorageExample example/logical_storage.cpp)
        target_link_libraries(iiSocietyContainerLogicalStorageExample PRIVATE iiSocietyContainer)
        target_compile_definitions(iiSocietyContainerLogicalStorageExample PRIVATE LOGICAL_STORAGE_EXAMPLE_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/resources")
        add_test(NAME iiSocietyContainer.logical_storage_example COMMAND iiSocietyContainerLogicalStorageExample)
    endif()
    target_link_libraries(iiSocietyContainerLogicalStorageTests PRIVATE iiSocietyContainer)
    set_target_properties(iiSocietyContainerLogicalStorageTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.logical_storage COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerLogicalStorageTests>)
    add_test(NAME iiSocietyContainer.logical_storage_safe COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerLogicalStorageTests> malformedRegistrationAndConflictingFilesNeverCreateAReplacement)
    add_test(NAME iiSocietyContainer.logical_storage_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_logical_storage.py")
    # Real file journals and atomic saves may wait behind other SDK builds on
    # shared external storage; this is a fixture budget, not a product deadline.
    set_tests_properties(iiSocietyContainer.logical_storage iiSocietyContainer.logical_storage_safe PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_executable(iiSocietyContainerRepositoryTests tests/file_repository.cpp)
    add_executable(iiSocietyContainerManagedStorageTests tests/managed_storage.cpp)
    target_link_libraries(iiSocietyContainerManagedStorageTests PRIVATE iiSocietyContainer::iiSocietyContainer)
    add_test(NAME iiSocietyContainer.managed_storage COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerManagedStorageTests>)
    add_executable(iiSocietyContainerMetadataLifecycleTests tests/metadata_lifecycle.cpp)
    target_link_libraries(iiSocietyContainerMetadataLifecycleTests PRIVATE iiSocietyContainer::iiSocietyContainer iiFileProvider::Catalog SQLite3::SQLite3)
    add_test(NAME iiSocietyContainer.metadata_lifecycle COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerMetadataLifecycleTests>)
    target_link_libraries(iiSocietyContainerRepositoryTests PRIVATE iiSocietyContainer::FileTree)
    add_test(NAME iiSocietyContainer.file_repository COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerRepositoryTests> @WORK@)
    add_executable(iiSocietyContainerRepositoryLockingTests tests/file_repository_locking.cpp)
    target_link_libraries(iiSocietyContainerRepositoryLockingTests PRIVATE iiSocietyContainer::FileTree iiFileProvider::Temporary)
    add_test(NAME iiSocietyContainer.file_repository_locking COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerRepositoryLockingTests> @WORK@)
    add_executable(iiSocietyContainerLoadingBenchmark EXCLUDE_FROM_ALL tests/loading_benchmark.cpp)
    target_link_libraries(iiSocietyContainerLoadingBenchmark PRIVATE iiSocietyContainer::iiSocietyContainer)
    target_link_libraries(iiSocietyContainerSharedStorageTests PRIVATE iiSocietyContainer::iiSocietyContainer iiFileProvider::Native)
    set_target_properties(iiSocietyContainerSharedStorageTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.shared_storage COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerSharedStorageTests>)
    set_tests_properties(iiSocietyContainer.shared_storage PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME iiSocietyContainer.shared_storage_model_contract COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerSharedStorageTests> directoryRefreshPublishesOnlyTheChangedRows)
    set_tests_properties(iiSocietyContainer.shared_storage_model_contract PROPERTIES TIMEOUT 120)
    add_test(NAME iiSocietyContainer.shared_storage_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_shared_storage.py")
    if(NOT CMAKE_CROSSCOMPILING)
        add_test(NAME iiSocietyContainer.directory_search COMMAND ${_society_test_runner}
            $<TARGET_FILE:iiSocietyContainerSharedStorageTests> directorySearchAndTypeSortUseCurrentOptions)
        set_tests_properties(iiSocietyContainer.directory_search PROPERTIES TIMEOUT 120)
        add_executable(iiSocietyContainerDirectoryBackgroundTests tests/directory_background.cpp)
        target_include_directories(iiSocietyContainerDirectoryBackgroundTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(iiSocietyContainerDirectoryBackgroundTests PRIVATE Qt6::Concurrent)
        add_test(NAME iiSocietyContainer.directory_background COMMAND ${_society_test_runner}
            $<TARGET_FILE:iiSocietyContainerDirectoryBackgroundTests>)
    endif()
    add_executable(iiSocietyContainerAliasTests tests/container_alias.cpp)
    target_link_libraries(iiSocietyContainerAliasTests PRIVATE iiSocietyContainer)
    add_test(NAME iiSocietyContainer.alias COMMAND iiSocietyContainerAliasTests)
    if(NOT CMAKE_CROSSCOMPILING)
        add_executable(iiSocietyContainerCTestSupportTests tests/ctest_support.cpp)
        add_test(NAME iiSocietyContainer.ctest_support COMMAND iiSocietyContainerCTestSupportTests)
        add_test(NAME iiSocietyContainer.foundation_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_foundation.py")
    endif()
    if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
        add_executable(iiSocietyContainerDiskImageTests tests/disk_image.cpp)
        target_link_libraries(iiSocietyContainerDiskImageTests PRIVATE iiSocietyContainer)
        set_target_properties(iiSocietyContainerDiskImageTests PROPERTIES AUTOMOC ON)
        add_test(NAME iiSocietyContainer.disk_image COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerDiskImageTests>)
        add_test(NAME iiSocietyContainer.disk_image_safe COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerDiskImageTests> ordinaryPackageLookupsDoNotPollDiskImages)
        add_test(NAME iiSocietyContainer.disk_image_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_disk_image.py")
        set_tests_properties(iiSocietyContainer.disk_image iiSocietyContainer.disk_image_safe PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)
        add_test(NAME iiSocietyContainer.disk_image_header COMMAND "${CMAKE_CXX_COMPILER}" -std=c++23
            -fsyntax-only "-I${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/disk_image_header.cpp")
    endif()
    add_executable(iiSocietyContainerModelStoreTests tests/model_store.cpp)
    target_link_libraries(iiSocietyContainerModelStoreTests PRIVATE iiSocietyContainer::iiSocietyContainer iiFileProvider::Native)
    set_target_properties(iiSocietyContainerModelStoreTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.model_store COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerModelStoreTests>)
    add_test(NAME iiSocietyContainer.model_store_invalid_tensors COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerModelStoreTests> validatesTensorDescriptorsAndPayload)
    set_tests_properties(iiSocietyContainer.model_store_invalid_tensors PROPERTIES TIMEOUT 180)
    add_test(NAME iiSocietyContainer.model_store_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_model_store.py")
    add_executable(iiSocietyContainerModelImportServiceTests tests/model_import_service.cpp)
    target_include_directories(iiSocietyContainerModelImportServiceTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/Models)
    target_link_libraries(iiSocietyContainerModelImportServiceTests PRIVATE iiSocietyContainer iiFileProvider::Temporary)
    set_target_properties(iiSocietyContainerModelImportServiceTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.model_import_service COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerModelImportServiceTests>)
    add_test(NAME iiSocietyContainer.model_import_offline COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerModelImportServiceTests> catalogOnlyModelSearchAndIdentityConflictsNeedNoObjectStore)
    set_tests_properties(iiSocietyContainer.model_import_service iiSocietyContainer.model_import_offline PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME iiSocietyContainer.model_import_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_model_import.py")
    add_executable(iiSocietyContainerNativeFileJobsTests tests/native_file_jobs.cpp)
    target_include_directories(iiSocietyContainerNativeFileJobsTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/Operations ${CMAKE_CURRENT_SOURCE_DIR}/src/Models)
    target_link_libraries(iiSocietyContainerNativeFileJobsTests PRIVATE iiSocietyContainer iiJob::iiJob iiFileProvider::Native)
    target_compile_definitions(iiSocietyContainerNativeFileJobsTests PRIVATE SOCIETY_TEST_RESOURCES="${CMAKE_CURRENT_SOURCE_DIR}/resources/test-workspaces")
    set_target_properties(iiSocietyContainerNativeFileJobsTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.native_file_jobs COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerNativeFileJobsTests>)
    add_test(NAME iiSocietyContainer.native_file_jobs_protected_metadata COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerNativeFileJobsTests> protectsInternalMetadata)
    add_test(NAME iiSocietyContainer.native_file_jobs_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_native_file_jobs.py")
    add_executable(iiSocietyContainerFlatModelContractTests tests/flat_model_contract_tests.cpp)
    target_compile_features(iiSocietyContainerFlatModelContractTests PRIVATE cxx_std_23)
    target_link_libraries(iiSocietyContainerFlatModelContractTests PRIVATE Qt6::Core)
    add_test(NAME iiSocietyContainer.flat_model_contract COMMAND iiSocietyContainerFlatModelContractTests)
    add_executable(iiSocietyContainerSignalRecorderTests tests/signal_recorder_tests.cpp)
    target_compile_features(iiSocietyContainerSignalRecorderTests PRIVATE cxx_std_23)
    target_link_libraries(iiSocietyContainerSignalRecorderTests PRIVATE Qt6::Core)
    set_target_properties(iiSocietyContainerSignalRecorderTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.signal_recorder COMMAND iiSocietyContainerSignalRecorderTests)
    add_executable(iiSocietyContainerFilesViewTests tests/files_view.cpp)
    target_link_libraries(iiSocietyContainerFilesViewTests PRIVATE iiSocietyContainer::iiSocietyContainer)
    set_target_properties(iiSocietyContainerFilesViewTests PROPERTIES AUTOMOC ON)
    add_test(NAME iiSocietyContainer.files_view COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerFilesViewTests>)
    add_test(NAME iiSocietyContainer.files_view_safe COMMAND ${_society_test_runner} $<TARGET_FILE:iiSocietyContainerFilesViewTests> rejectsPaths:nul)
    add_test(NAME iiSocietyContainer.files_view_ctest_contract COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ctest_files_view.py")
endif()

install(TARGETS iiSocietyContainer iiSocietyContainerFileTree iiSocietyContainerMaintenance iiSocietyContainerMobileStorage EXPORT iiSocietyContainerTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    FRAMEWORK DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
if(TARGET iiSocietyContainerDriveTool)
    install(TARGETS iiSocietyContainerDriveTool RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES src/Cache/model_cache.py DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/python)
endif()
if(TARGET iiSocietyContainerMaintenanceTool)
    install(TARGETS iiSocietyContainerMaintenanceTool RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(FILES src/Storage/provider_layout.py DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/python)
install(FILES iiSocietyContainer.h iiSocietyContainerExport.h Container.h FileTree.h DirectoryStorage.h StorageMaintenance.h FileRepository.h SocietyDrive.h DiskImage.h SharedStorage.h FilesView.h FileOperations.h
    FileDirectory.h ModelType.h ModelClassifier.h ModelStore.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES src/Index/InventoryIndex.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES src/Models/ModelImportService.h src/Models/ModelImportSource.h src/Models/ContainerJobStorage.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES src/Operations/FileJobService.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES platform/android/AndroidStorage.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES src/Store/StoreSection.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/src/Store)
install(FILES README.md docs/FileLoading.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer COMPONENT Documentation)
if(BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "iOS")
    foreach(_qt_target IN ITEMS iiSocietyContainer iiSocietyContainerSharing iiSocietyContainerGui)
        if(TARGET "${_qt_target}")
            add_test(NAME "${_qt_target}.ios_qt_static" COMMAND "${CMAKE_COMMAND}"
                "-DTARGET_TYPE=$<TARGET_PROPERTY:${_qt_target},TYPE>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/ios_qt_target_type.cmake")
        endif()
    endforeach()
    foreach(_framework IN ITEMS iiSocietyContainer iiSocietyContainerFileTree
            iiSocietyContainerMaintenance iiSocietyContainerSharing iiSocietyContainerGui)
        if(TARGET "${_framework}")
            get_target_property(_framework_type "${_framework}" TYPE)
            if(_framework_type STREQUAL "SHARED_LIBRARY")
                add_test(NAME "${_framework}.ios_framework_identifier" COMMAND "${CMAKE_COMMAND}"
                    "-DBUNDLE=$<TARGET_BUNDLE_DIR:${_framework}>" "-DEXPECTED=com.iisacc.${_framework}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/ios_framework_identifier.cmake")
            endif()
        endif()
    endforeach()
endif()
if(BUILD_TESTING)
    add_test(NAME iiSocietyContainer.documentation_install COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}" "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}"
        "-DDATA_DIR=${CMAKE_INSTALL_DATADIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/documentation_install.cmake")
    set_tests_properties(iiSocietyContainer.documentation_install PROPERTIES RUN_SERIAL TRUE)
endif()
install(FILES tools/migrate_directory.py DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/tools)
install(FILES docs/ManagedFiles.md docs/Models.md docs/Files.md docs/FileActions.md docs/FileTree.md docs/DirectoryStorage.md docs/GenerationHistory.md docs/ContainerAliases.md docs/StorageMaintenance.md docs/DiskImage.md docs/NativeBuild.md docs/FilePresentation.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/docs)
install(FILES docs/APPLE_TEST_LIFETIME.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/docs COMPONENT Documentation)
install(FILES docs/Space.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/docs)
install(FILES docs/LogicalStorage.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/docs)
install(DIRECTORY platform/apple platform/ios platform/android DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/platform
    PATTERN "*Tests.swift" EXCLUDE PATTERN "._*" EXCLUDE PATTERN ".DS_Store" EXCLUDE)
install(FILES platform/macos/README.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/platform/macos)
install(FILES platform/desktop/README.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiSocietyContainer/platform/desktop)
install(FILES cmake/QtApple.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiSocietyContainer)
install(EXPORT iiSocietyContainerTargets
    FILE iiSocietyContainerTargets.cmake
    NAMESPACE iiSocietyContainer::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiSocietyContainer
)
configure_package_config_file(cmake/iiSocietyContainerConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/iiSocietyContainerConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiSocietyContainer
)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/iiSocietyContainerConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/iiSocietyContainerConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/iiSocietyContainerConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/iiSocietyContainer
)

install(FILES StorageMap.h StorageDirectoryModel.h StorageModelCatalog.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
