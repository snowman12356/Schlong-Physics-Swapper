cmake_minimum_required(VERSION 3.24)
project(SchlongPhysicsSwapper VERSION 2.3.0.8 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT DEFINED ENV{COMMONLIB_SSE_FOLDER})
  message(FATAL_ERROR "Set COMMONLIB_SSE_FOLDER to CommonLibSSE-NG")
endif()
include(FetchContent)
if(POLICY CMP0169)
  # The Menu Framework dependency is used only for its headers. Avoid adding
  # the example plugin's own targets while keeping CMake 4.x configuration quiet.
  cmake_policy(SET CMP0169 OLD)
endif()
FetchContent_Declare(mcp_sdk URL https://github.com/QTR-Modding/SKSE-Menu-Framework-3-Example/archive/refs/heads/master.zip DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_GetProperties(mcp_sdk)
if(NOT mcp_sdk_POPULATED)
  FetchContent_Populate(mcp_sdk)
endif()
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR ON CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("$ENV{COMMONLIB_SSE_FOLDER}" "${CMAKE_BINARY_DIR}/commonlib")
list(APPEND CMAKE_MODULE_PATH "$ENV{COMMONLIB_SSE_FOLDER}/cmake")
include(CommonLibSSE)

# SPS is validated against alandtse/CommonLibSSE-NG v15.4.0. That release moved
# TESForm raw ID resolution to master position and added BSSubIndexTriShape
# segment counts, both of which are visible through the headers SPS includes.
# Older checkouts build but are not what the release was verified against, so
# fail loudly rather than silently producing a DLL from an untested tree.
#
# CommonLibSSE-NG does not export its version as a CMake variable (the compile
# definition is PRIVATE to its own target), so read it from the checkout's
# project() block, which is what actually governs the headers being compiled.
set(SPS_COMMONLIB_MINIMUM 15.4.0)
file(READ "$ENV{COMMONLIB_SSE_FOLDER}/CMakeLists.txt" SPS_COMMONLIB_CMAKE_TEXT)
if(SPS_COMMONLIB_CMAKE_TEXT MATCHES "project\\([ \t\r\n]*CommonLibSSE[^)]*VERSION[ \t\r\n]+([0-9]+\\.[0-9]+\\.[0-9]+)")
  set(SPS_COMMONLIB_VERSION "${CMAKE_MATCH_1}")
else()
  set(SPS_COMMONLIB_VERSION "")
endif()
if(NOT SPS_COMMONLIB_VERSION OR SPS_COMMONLIB_VERSION VERSION_LESS SPS_COMMONLIB_MINIMUM)
  message(FATAL_ERROR
    "SPS requires CommonLibSSE-NG ${SPS_COMMONLIB_MINIMUM} or newer; found '${SPS_COMMONLIB_VERSION}'.\n"
    "Point COMMONLIB_SSE_FOLDER at an alandtse/CommonLibSSE-NG v${SPS_COMMONLIB_MINIMUM} checkout.")
endif()
message(STATUS "SPS: CommonLibSSE-NG ${SPS_COMMONLIB_VERSION} (minimum ${SPS_COMMONLIB_MINIMUM})")
# SimpleIni ships a CMake config in some vcpkg revisions and is header-only in
# others, so use the package target when available and otherwise use vcpkg's
# include directory directly.
find_package(SimpleIni CONFIG QUIET)
option(SPS_BUILD_API_TEST_PLUGIN "Build the developer-only SPS API smoke-test plugin" OFF)
option(SPS_BUILD_CORE_TESTS "Build the game-independent SPS core tests" ON)

add_library(SPSCore STATIC    src/api/ExternalControlRegistry.cpp
    src/api/ExternalControlRegistry.h
    src/diagnostics/ActivityLog.cpp
    src/diagnostics/ActivityLog.h
    src/diagnostics/PhysicsFileScan.cpp
    src/diagnostics/PhysicsFileScan.h
    src/controllers/ActorContext.h
    src/controllers/ActorWorkLifetime.cpp
    src/controllers/ActorWorkLifetime.h
    src/controllers/BasicNpcPool.cpp
    src/controllers/BasicNpcPool.h
    src/controllers/ManagedActorRegistry.cpp
    src/controllers/ManagedActorRegistry.h
    src/controllers/ActorRequestLedger.cpp
    src/controllers/ActorRequestLedger.h
    src/controllers/BasicNpcPolicy.cpp
    src/controllers/BasicNpcPolicy.h
    src/controllers/ExecutionClock.h
    src/controllers/PapyrusOperationGate.h
    src/controllers/SceneState.h
    src/controllers/PhysicsOwnershipController.cpp
    src/controllers/PhysicsOwnershipController.h
    src/controllers/PositionController.cpp
    src/controllers/PositionController.h
    src/controllers/PoseTargets.h
    src/controllers/RecoveryController.cpp
    src/controllers/SoftRecoveryCoordinator.cpp
    src/controllers/SoftRecoveryCoordinator.h
    src/controllers/RecoveryController.h
    src/menu/Catalog.cpp
    src/menu/Catalog.h
    src/menu/MenuPrefs.cpp
    src/menu/MenuPrefs.h
    src/menu/SettingsDraft.cpp
    src/menu/SettingsDraft.h
    src/PhysicsDecision.cpp
    src/PhysicsDecision.h
    src/Settings.h
    src/SettingsStore.cpp
    src/SettingsStore.h)
target_include_directories(SPSCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
# The core tests check the shipped INI template against the keys the parser
# reads, so the template cannot drift out of step with the code. The template is
# also staged beside the test binaries, because a packaged build runs from a
# temporary source mirror that no longer exists when tests are run later.
add_custom_command(TARGET SPSCore POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config/SchlongPhysicsSwapper.ini"
        "$<TARGET_FILE_DIR:SPSCore>/SchlongPhysicsSwapper.ini"
    VERBATIM)
if(TARGET SimpleIni::SimpleIni)
  target_link_libraries(SPSCore PUBLIC SimpleIni::SimpleIni)
else()
  target_include_directories(SPSCore PUBLIC
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
endif()
if(MSVC)
  target_compile_options(SPSCore PRIVATE /W4)
endif()

add_commonlibsse_plugin(${PROJECT_NAME} AUTHOR "snowman12356" SOURCES
    src/plugin.cpp
    src/SPSAPI.h
    src/controllers/ArousalController.cpp
    src/controllers/ArousalController.h
    src/controllers/SceneController.cpp
    src/controllers/SceneController.h
    src/controllers/SceneState.h
    src/diagnostics/Diagnostics.cpp
    src/diagnostics/Diagnostics.h
    src/diagnostics/SupportReport.cpp
    src/diagnostics/SupportReport.h
    src/menu/Framework.h
    src/menu/FrameworkExports.h
    src/menu/Panel.cpp
    src/menu/Panel.h
    src/menu/Theme.cpp
    src/menu/Theme.h
    src/menu/Widgets.cpp
    src/menu/Widgets.h
    src/menu/pages/Dashboard.cpp
    src/menu/pages/MenuSettings.cpp
    src/menu/pages/Pages.h
    src/runtime/Compatibility.cpp
    src/runtime/Compatibility.h
    src/runtime/ActorIdentity.cpp
    src/runtime/ActorIdentity.h
    src/runtime/SchlongPresence.cpp
    src/runtime/SchlongPresence.h
    src/controllers/SchlongPresence.h
    src/runtime/ActorBridgeAdapter.cpp
    src/runtime/ActorBridgeAdapter.h
    src/runtime/ApiActorReads.cpp
    src/runtime/ApiActorReads.h
    src/runtime/BasicNpcRuntime.cpp
    src/runtime/BasicNpcRuntime.h
    src/runtime/ManagedNpcRuntime.cpp
    src/runtime/ManagedNpcRuntime.h
    src/runtime/PapyrusGateway.cpp
    src/runtime/PapyrusGateway.h
    src/runtime/PhysicsOwnershipAdapter.cpp
    src/runtime/PhysicsOwnershipAdapter.h
    src/runtime/PositionBackendAdapter.cpp
    src/runtime/PositionBackendAdapter.h
    src/runtime/ShaftPoseTracker.h
    src/runtime/SosPoseAngle.cpp
    src/runtime/SosPoseAngle.h)
target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE "${mcp_sdk_SOURCE_DIR}/include")
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(${PROJECT_NAME} PRIVATE SPSCore)
if(MSVC)
  target_compile_options(${PROJECT_NAME} PRIVATE /W4)
endif()

if(SPS_BUILD_CORE_TESTS)
  enable_testing()
  add_executable(SPSCoreTests tests/PhysicsDecisionTests.cpp tests/SPSAPIContractTests.cpp)
  target_link_libraries(SPSCoreTests PRIVATE SPSCore)
  if(MSVC)
    target_compile_options(SPSCoreTests PRIVATE /W4)
  endif()
  add_test(NAME SPSCoreTests COMMAND SPSCoreTests)
  add_dependencies(${PROJECT_NAME} SPSCoreTests)
  add_executable(SPSDiagnosticsTests tests/DiagnosticsTests.cpp)
  target_link_libraries(SPSDiagnosticsTests PRIVATE SPSCore)
  if(MSVC)
    target_compile_options(SPSDiagnosticsTests PRIVATE /W4)
  endif()
  add_test(NAME SPSDiagnosticsTests COMMAND SPSDiagnosticsTests)
  add_dependencies(${PROJECT_NAME} SPSDiagnosticsTests)
  add_executable(SPSActorRegistryTests tests/ManagedActorRegistryTests.cpp tests/ActorRequestLedgerTests.cpp tests/BasicNpcPolicyTests.cpp tests/BasicNpcPoolTests.cpp tests/PoseAngleTests.cpp tests/PoseTargetsTests.cpp)
  target_link_libraries(SPSActorRegistryTests PRIVATE SPSCore)
  if(MSVC)
    target_compile_options(SPSActorRegistryTests PRIVATE /W4)
  endif()
  add_test(NAME SPSActorRegistryTests COMMAND SPSActorRegistryTests)
  add_dependencies(${PROJECT_NAME} SPSActorRegistryTests)
  add_executable(SPSSoftRecoveryTests tests/SoftRecoveryCoordinatorTests.cpp)
  target_link_libraries(SPSSoftRecoveryTests PRIVATE SPSCore)
  if(MSVC)
    target_compile_options(SPSSoftRecoveryTests PRIVATE /W4)
  endif()
  add_test(NAME SPSSoftRecoveryTests COMMAND SPSSoftRecoveryTests)
  add_dependencies(${PROJECT_NAME} SPSSoftRecoveryTests)
  add_executable(SPSMenuModelTests tests/MenuModelTests.cpp)
  target_link_libraries(SPSMenuModelTests PRIVATE SPSCore)
  if(MSVC)
    target_compile_options(SPSMenuModelTests PRIVATE /W4)
  endif()
  add_test(NAME SPSMenuModelTests COMMAND SPSMenuModelTests)
  add_dependencies(${PROJECT_NAME} SPSMenuModelTests)
endif()
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
if(SPS_BUILD_API_TEST_PLUGIN)
  add_commonlibsse_plugin(SPSAPITestPlugin
      AUTHOR "snowman12356"
      SOURCES tests/SPSAPITestPlugin.cpp src/SPSAPI.h)
  target_include_directories(SPSAPITestPlugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_compile_definitions(SPSAPITestPlugin PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_precompile_headers(SPSAPITestPlugin PRIVATE src/PCH.h)
endif()

install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION "SKSE/Plugins")
install(FILES
    config/SchlongPhysicsSwapper.ini
    config/CBPCMasterConfig_ZZZ_SchlongPhysicsSwapper.txt
    config/CBPConfig_ZZZ_SchlongPhysicsSwapper.txt
    DESTINATION "SKSE/Plugins"
)
install(FILES scripts/SPS_SexLabBridge.pex DESTINATION "Scripts")
install(FILES scripts/Source/SPS_SexLabBridge.psc DESTINATION "Source/Scripts")
install(FILES scripts/SPS_PositionBridge.pex DESTINATION "Scripts")
install(FILES scripts/Source/SPS_PositionBridge.psc DESTINATION "Source/Scripts")
install(FILES scripts/SPS_ArousalBridge.pex DESTINATION "Scripts")
install(FILES scripts/Source/SPS_ArousalBridge.psc DESTINATION "Source/Scripts")
install(FILES scripts/SPS_FSMPBridge.pex DESTINATION "Scripts")
install(FILES scripts/Source/SPS_FSMPBridge.psc DESTINATION "Source/Scripts")
install(FILES scripts/SPS_PoseAngle.pex DESTINATION "Scripts")
install(FILES scripts/Source/SPS_PoseAngle.psc DESTINATION "Source/Scripts")
install(FILES scripts/SPS_OStimBridge.pex DESTINATION "Optional/OStim/Scripts")
install(FILES scripts/Source/SPS_OStimBridge.psc DESTINATION "Optional/OStim/Source/Scripts")
install(FILES
    "compat/SOFTBODY SPS/SKSE/Plugins/hdtSkinnedMeshConfigs/MaleGenitals.xml"
    "compat/SOFTBODY SPS/SKSE/Plugins/hdtSkinnedMeshConfigs/MaleGenitalsSoft.xml"
    "compat/SOFTBODY SPS/SKSE/Plugins/hdtSkinnedMeshConfigs/MaleGenitalsToAnus.xml"
    DESTINATION "Optional/SOFTBODY SPS/SKSE/Plugins/hdtSkinnedMeshConfigs"
)
install(FILES "compat/SOFTBODY SPS/README.md" DESTINATION "Optional/SOFTBODY SPS")
install(FILES "compat/Personal Physics/SKSE/Plugins/hdtSkinnedMeshConfigs/MaleGenitals.xml"
    DESTINATION "Optional/Personal Physics/SKSE/Plugins/hdtSkinnedMeshConfigs")
install(FILES "compat/Personal Physics/README.md" DESTINATION "Optional/Personal Physics")
install(DIRECTORY fomod DESTINATION ".")
