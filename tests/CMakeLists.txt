function(proxyq_test name)
    add_executable(proxyq_${name} "${CMAKE_CURRENT_SOURCE_DIR}/${name}.cpp")
    target_link_libraries(proxyq_${name} PRIVATE proxyq::proxyq ${ARGN})
    if(MSVC)
        target_compile_options(proxyq_${name} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(proxyq_${name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME proxyq_${name} COMMAND proxyq_${name})
    set_tests_properties(proxyq_${name} PROPERTIES TIMEOUT 30)
endfunction()

function(proxyq_header name target)
    string(REPLACE "/" "_" unit "${name}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/probe_${unit}.cpp" "#include <proxyq/${name}.hpp>\n")
    add_library(proxyq_header_${unit} OBJECT "${CMAKE_CURRENT_BINARY_DIR}/probe_${unit}.cpp")
    target_link_libraries(proxyq_header_${unit} PRIVATE "${target}")
endfunction()

foreach(header types statistics detail/evidence detail/series ProxyService proxyq)
    proxyq_header("${header}" proxyq::proxyq)
endforeach()
proxyq_test(semantics)
proxyq_test(operations)
proxyq_test(target_statistics)

if(TARGET proxyq_compare)
    add_test(NAME proxyq_compare COMMAND proxyq_compare)
endif()
if(PROXYQ_INSTALL)
    add_test(NAME proxyq_installed_consumer COMMAND "${CMAKE_COMMAND}"
        "-DROOT=${PROJECT_BINARY_DIR}" "-DGENERATOR=${CMAKE_GENERATOR}"
        "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}" "-DCOMPILER=${CMAKE_CXX_COMPILER}"
        "-DCONFIG=$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,Release>"
        "-DINCLUDEDIR=${CMAKE_INSTALL_INCLUDEDIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/install.cmake")
    set_tests_properties(proxyq_installed_consumer PROPERTIES TIMEOUT 180)
endif()
