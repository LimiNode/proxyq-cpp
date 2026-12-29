cmake_minimum_required(VERSION 3.21)
project(proxyq VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
option(PROXYQ_BUILD_TESTS "Build local tests" ${PROJECT_IS_TOP_LEVEL})
option(PROXYQ_BUILD_EXAMPLES "Build offline examples" ${PROJECT_IS_TOP_LEVEL})
option(PROXYQ_INSTALL "Install ProxyQ headers and CMake package" ${PROJECT_IS_TOP_LEVEL})

find_package(Threads REQUIRED)
add_library(proxyq INTERFACE)
add_library(proxyq::proxyq ALIAS proxyq)
target_compile_features(proxyq INTERFACE cxx_std_17)
target_include_directories(proxyq INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(proxyq INTERFACE Threads::Threads)
if(WIN32)
    target_link_libraries(proxyq INTERFACE ws2_32)
endif()

if(PROXYQ_BUILD_EXAMPLES)
    add_executable(proxyq_compare examples/compare.cpp)
    target_link_libraries(proxyq_compare PRIVATE proxyq::proxyq)
endif()

if(PROXYQ_INSTALL)
    set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/proxyq")
    install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/proxyq")
    install(TARGETS proxyq EXPORT proxyqTargets)
    install(EXPORT proxyqTargets NAMESPACE proxyq:: DESTINATION "${package_dir}")
    configure_package_config_file(cmake/proxyqConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/proxyqConfig.cmake" INSTALL_DESTINATION "${package_dir}")
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/proxyqConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}" COMPATIBILITY SameMinorVersion ARCH_INDEPENDENT)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/proxyqConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/proxyqConfigVersion.cmake" DESTINATION "${package_dir}")
endif()

if(PROXYQ_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
