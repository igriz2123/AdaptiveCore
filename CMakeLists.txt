cmake_minimum_required(VERSION 3.20)

project(AdaptiveCore)

set(CMAKE_CXX_STANDARD 17)

option(ADAPTIVECORE_ENABLE_OFFICIAL_PGM "Build the optional official DynamicPGM adapter and semantic tests" OFF)

if(ADAPTIVECORE_ENABLE_OFFICIAL_PGM)
    add_library(AdaptiveCoreOfficialPGM STATIC src/index/OfficialDynamicPGMIndex.cpp)
    target_include_directories(AdaptiveCoreOfficialPGM SYSTEM PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pgm-index/include")
    target_compile_features(AdaptiveCoreOfficialPGM PUBLIC cxx_std_17)
endif()

add_executable(AdaptiveCore
    src/main.cpp
    src/index/BPlusTree.cpp
    src/index/HashIndex.cpp
    src/index/PGMIndex.cpp
    src/storage/StorageEngine.cpp
)

enable_testing()

if(ADAPTIVECORE_ENABLE_OFFICIAL_PGM)
    add_executable(OfficialDynamicPGMIndexTests
        tests/OfficialDynamicPGMIndexTests.cpp
        src/index/PGMIndex.cpp
        src/index/HashIndex.cpp
        src/storage/StorageEngine.cpp
    )
    target_link_libraries(OfficialDynamicPGMIndexTests PRIVATE AdaptiveCoreOfficialPGM)
    add_test(NAME OfficialDynamicPGMIndexTests COMMAND OfficialDynamicPGMIndexTests)
endif()

find_package(Threads REQUIRED)
add_library(AdaptiveCoreOnline STATIC
    src/migration/OnlineAdaptiveIndex.cpp
    src/migration/MigrationBackend.cpp
    src/index/BPlusTree.cpp
    src/index/PGMIndex.cpp
)
target_link_libraries(AdaptiveCoreOnline PUBLIC Threads::Threads)
if(ADAPTIVECORE_ENABLE_OFFICIAL_PGM)
    target_link_libraries(AdaptiveCoreOnline PUBLIC AdaptiveCoreOfficialPGM)
    target_compile_definitions(AdaptiveCoreOnline PUBLIC ADAPTIVECORE_ENABLE_OFFICIAL_PGM=1)
endif()

add_library(AdaptiveCoreOnlineControl STATIC
    src/adaptive/OnlineMigrationController.cpp
    src/adaptive/MigrationCostPolicy.cpp
    src/adaptive/WorkloadAnalyzer.cpp
    src/adaptive/WorkloadDrift.cpp
)
target_link_libraries(AdaptiveCoreOnlineControl PUBLIC AdaptiveCoreOnline)

add_executable(OnlineMigrationControllerTests tests/OnlineMigrationControllerTests.cpp)
target_link_libraries(OnlineMigrationControllerTests PRIVATE AdaptiveCoreOnlineControl)
add_test(NAME OnlineMigrationControllerTests COMMAND OnlineMigrationControllerTests)

add_executable(StorageIntegrationTests
    tests/StorageIntegrationTests.cpp
    src/storage/StorageEngine.cpp
    src/index/HashIndex.cpp
)
target_link_libraries(StorageIntegrationTests PRIVATE AdaptiveCoreOnlineControl)
add_test(NAME StorageIntegrationTests COMMAND StorageIntegrationTests)

# Isolated from MemoryFootprintExperiment.cpp's global allocation overrides.
add_library(AdaptiveCoreMatched STATIC
    src/benchmark/WorkloadTrace.cpp
    src/benchmark/MatchedWorkloadExperiment.cpp
    src/benchmark/MatchedExperimentReporter.cpp
    src/benchmark/ProcessResources.cpp
    src/benchmark/ResearchMeasurement.cpp
    src/benchmark/BenchmarkRunner.cpp
    src/benchmark/DatasetGenerator.cpp
    src/adaptive/AdaptiveIndex.cpp
    src/adaptive/AdaptivePolicy.cpp
    src/index/HashIndex.cpp
)
target_link_libraries(AdaptiveCoreMatched PUBLIC AdaptiveCoreOnlineControl)
if(WIN32)
    target_link_libraries(AdaptiveCoreMatched PUBLIC psapi)
endif()
add_executable(AdaptiveCoreMatchedExperiment src/benchmark/MatchedExperimentMain.cpp)
target_link_libraries(AdaptiveCoreMatchedExperiment PRIVATE AdaptiveCoreMatched)
add_executable(MatchedWorkloadExperimentTests tests/MatchedWorkloadExperimentTests.cpp)
target_link_libraries(MatchedWorkloadExperimentTests PRIVATE AdaptiveCoreMatched)
add_test(NAME MatchedWorkloadExperimentTests COMMAND MatchedWorkloadExperimentTests)
add_executable(ResourceMeasurementTests tests/ResourceMeasurementTests.cpp)
target_link_libraries(ResourceMeasurementTests PRIVATE AdaptiveCoreMatched)
add_test(NAME ResourceMeasurementTests COMMAND ResourceMeasurementTests)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME IsolatedRunnerTests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/IsolatedRunnerTests.py $<TARGET_FILE:AdaptiveCoreMatchedExperiment>)

# Performance execution is separate from the locked correctness/wave harness.
add_library(AdaptiveCorePerformance STATIC
    src/benchmark/ArrivalScheduler.cpp
    src/benchmark/PerformanceRunner.cpp
    src/benchmark/PerformanceReporter.cpp
)
target_link_libraries(AdaptiveCorePerformance PUBLIC AdaptiveCoreMatched)
add_executable(AdaptiveCorePerformanceExperiment src/benchmark/PerformanceMain.cpp)
target_link_libraries(AdaptiveCorePerformanceExperiment PRIVATE AdaptiveCorePerformance)
add_executable(PerformanceRunnerTests tests/PerformanceRunnerTests.cpp)
target_link_libraries(PerformanceRunnerTests PRIVATE AdaptiveCorePerformance)
add_test(NAME PerformanceRunnerTests COMMAND PerformanceRunnerTests)
add_test(NAME PerformanceCliTests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PerformanceCliTests.py $<TARGET_FILE:AdaptiveCorePerformanceExperiment>)

add_library(AdaptiveCoreResearch STATIC src/benchmark/ResearchWorkload.cpp src/benchmark/ResearchReversal.cpp)
target_link_libraries(AdaptiveCoreResearch PUBLIC AdaptiveCorePerformance)
add_executable(AdaptiveCoreResearchPilot src/benchmark/ResearchPilotMain.cpp)
target_link_libraries(AdaptiveCoreResearchPilot PRIVATE AdaptiveCoreResearch)
add_executable(AdaptiveCoreDemo src/benchmark/AdaptiveCoreDemoMain.cpp)
target_link_libraries(AdaptiveCoreDemo PRIVATE AdaptiveCoreResearch)
add_executable(ResearchPilotTests tests/ResearchPilotTests.cpp)
target_link_libraries(ResearchPilotTests PRIVATE AdaptiveCoreResearch)
add_test(NAME ResearchPilotTests COMMAND ResearchPilotTests)
add_test(NAME ResearchPilotCliTests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/ResearchPilotCliTests.py $<TARGET_FILE:AdaptiveCoreResearchPilot>)
add_test(NAME ResearchTelemetryTests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/ResearchTelemetryTests.py)
add_test(NAME AdaptiveCoreDashboardTests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/AdaptiveCoreDashboardTests.py
    $<TARGET_FILE:AdaptiveCoreDemo> $<TARGET_FILE:AdaptiveCoreResearchPilot>)
set_tests_properties(AdaptiveCoreDashboardTests PROPERTIES TIMEOUT 60)

add_executable(IndexContractTests
    tests/IndexContractTests.cpp
    src/index/HashIndex.cpp
    src/adaptive/AdaptiveIndex.cpp
    src/adaptive/AdaptivePolicy.cpp
    src/adaptive/WorkloadAnalyzer.cpp
)
target_link_libraries(IndexContractTests PRIVATE AdaptiveCoreOnline)
add_test(NAME IndexContractTests COMMAND IndexContractTests)

add_executable(OnlineMigrationTests tests/OnlineMigrationTests.cpp)
target_link_libraries(OnlineMigrationTests PRIVATE AdaptiveCoreOnline)
add_test(NAME OnlineMigrationTests COMMAND OnlineMigrationTests)

add_executable(MultiClientMigrationTests tests/MultiClientMigrationTests.cpp)
target_link_libraries(MultiClientMigrationTests PRIVATE AdaptiveCoreMatched)
add_test(NAME MultiClientMigrationTests COMMAND MultiClientMigrationTests --controlled)
set_tests_properties(MultiClientMigrationTests PROPERTIES TIMEOUT 60)

add_executable(MigrationBackendTests tests/MigrationBackendTests.cpp)
target_link_libraries(MigrationBackendTests PRIVATE AdaptiveCoreOnline)
add_test(NAME MigrationBackendTests COMMAND MigrationBackendTests)

add_executable(OfficialMigrationBackendTests
    tests/OfficialMigrationBackendTests.cpp
    src/adaptive/AdaptivePolicy.cpp
)
target_link_libraries(OfficialMigrationBackendTests PRIVATE AdaptiveCoreOnline)
add_test(NAME OfficialMigrationBackendTests COMMAND OfficialMigrationBackendTests)

add_executable(AdaptiveCoreOnlineDemo src/benchmark/OnlineMigrationMain.cpp)
target_link_libraries(AdaptiveCoreOnlineDemo PRIVATE AdaptiveCoreOnline)

add_executable(TestCheckTests tests/TestCheckTests.cpp)
# Exercise our checks with NDEBUG even in Debug builds.
target_compile_definitions(TestCheckTests PRIVATE NDEBUG)
add_test(NAME TestCheckTests COMMAND TestCheckTests)
add_test(NAME TestCheckFailureTests
    COMMAND ${CMAKE_COMMAND}
        "-DTEST_EXECUTABLE=$<TARGET_FILE:TestCheckTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyCheckFailure.cmake"
)

add_executable(AdaptiveCoreTests
    tests/IndexTests.cpp
    src/index/BPlusTree.cpp
    src/index/HashIndex.cpp
    src/storage/StorageEngine.cpp
)

add_test(NAME AdaptiveCoreTests COMMAND AdaptiveCoreTests)

add_executable(DatasetGeneratorTests
    tests/DatasetGeneratorTests.cpp
    src/benchmark/DatasetGenerator.cpp
)

add_test(NAME DatasetGeneratorTests COMMAND DatasetGeneratorTests)

add_executable(BenchmarkRunnerTests
    tests/BenchmarkRunnerTests.cpp
    src/adaptive/AdaptiveIndex.cpp
    src/adaptive/AdaptivePolicy.cpp
    src/adaptive/WorkloadAnalyzer.cpp
    src/benchmark/BenchmarkRunner.cpp
    src/index/BPlusTree.cpp
    src/index/HashIndex.cpp
    src/index/PGMIndex.cpp
)

add_test(NAME BenchmarkRunnerTests COMMAND BenchmarkRunnerTests)

add_executable(BenchmarkReporterTests
    tests/BenchmarkReporterTests.cpp
    src/benchmark/BenchmarkReporter.cpp
    src/benchmark/BenchmarkRunner.cpp
)

add_test(NAME BenchmarkReporterTests COMMAND BenchmarkReporterTests)

add_executable(PGMIndexTests
    tests/PGMIndexTests.cpp
    src/index/PGMIndex.cpp
)

add_test(NAME PGMIndexTests COMMAND PGMIndexTests)

add_executable(PgmEpsilonExperimentTests
    tests/PgmEpsilonExperimentTests.cpp
    src/benchmark/BenchmarkRunner.cpp
    src/benchmark/DatasetGenerator.cpp
    src/benchmark/PgmEpsilonExperiment.cpp
    src/index/PGMIndex.cpp
)

add_test(NAME PgmEpsilonExperimentTests COMMAND PgmEpsilonExperimentTests)

add_executable(MemoryFootprintExperimentTests
    tests/MemoryFootprintExperimentTests.cpp
    src/adaptive/AdaptiveIndex.cpp
    src/adaptive/AdaptivePolicy.cpp
    src/adaptive/WorkloadAnalyzer.cpp
    src/benchmark/DatasetGenerator.cpp
    src/benchmark/MemoryFootprintExperiment.cpp
    src/index/BPlusTree.cpp
    src/index/HashIndex.cpp
    src/index/PGMIndex.cpp
)

add_test(NAME MemoryFootprintExperimentTests
         COMMAND MemoryFootprintExperimentTests)

add_executable(AdaptiveIndexTests
    tests/AdaptiveIndexTests.cpp
    src/adaptive/AdaptiveIndex.cpp
    src/adaptive/AdaptivePolicy.cpp
    src/adaptive/WorkloadAnalyzer.cpp
    src/index/BPlusTree.cpp
    src/index/HashIndex.cpp
    src/index/PGMIndex.cpp
)

add_test(NAME AdaptiveIndexTests COMMAND AdaptiveIndexTests)

add_executable(ChangingWorkloadExperimentTests
    tests/ChangingWorkloadExperimentTests.cpp
    src/adaptive/AdaptiveIndex.cpp
    src/adaptive/AdaptivePolicy.cpp
    src/adaptive/WorkloadAnalyzer.cpp
    src/benchmark/ChangingWorkloadExperiment.cpp
    src/index/BPlusTree.cpp
    src/index/HashIndex.cpp
    src/index/PGMIndex.cpp
)

add_test(NAME ChangingWorkloadExperimentTests
         COMMAND ChangingWorkloadExperimentTests)

add_executable(AdaptiveCoreBenchmark
    src/benchmark/BenchmarkMain.cpp
    src/adaptive/AdaptiveIndex.cpp
    src/adaptive/AdaptivePolicy.cpp
    src/adaptive/WorkloadAnalyzer.cpp
    src/benchmark/BenchmarkReporter.cpp
    src/benchmark/BenchmarkRunner.cpp
    src/benchmark/ChangingWorkloadExperiment.cpp
    src/benchmark/DatasetGenerator.cpp
    src/benchmark/PgmEpsilonExperiment.cpp
    src/benchmark/MemoryFootprintExperiment.cpp
    src/index/BPlusTree.cpp
    src/index/HashIndex.cpp
    src/index/PGMIndex.cpp
)
