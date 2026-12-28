cmake_minimum_required(VERSION 3.21)
project(proxyq VERSION 0.1.0 LANGUAGES CXX)

option(PROXYQ_BUILD_TESTS "Build deterministic offline tests" ${PROJECT_IS_TOP_LEVEL})
option(PROXYQ_INSTALL "Install ProxyQ headers and CMake package" ON)

add_library(proxyq INTERFACE)
add_library(proxyq::proxyq ALIAS proxyq)
target_compile_features(proxyq INTERFACE cxx_std_17)
target_include_directories(proxyq INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

if(PROXYQ_BUILD_TESTS)
  enable_testing()
  add_executable(proxyq_tests tests/proxyq_tests.cpp)
  target_link_libraries(proxyq_tests PRIVATE proxyq)
  add_test(NAME proxyq_tests COMMAND proxyq_tests)
endif()

if(PROXYQ_INSTALL)
  include(GNUInstallDirs)
  include(CMakePackageConfigHelpers)
  install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(TARGETS proxyq EXPORT proxyqTargets)
  install(EXPORT proxyqTargets NAMESPACE proxyq:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/proxyq)
  configure_package_config_file(cmake/proxyqConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/proxyqConfig.cmake INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/proxyq)
  write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/proxyqConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/proxyqConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/proxyqConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/proxyq)
endif()
