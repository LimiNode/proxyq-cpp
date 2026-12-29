# Stand in for a parent supplying one explicitly configured HTTP-only client.
# Production builds do not load this file or configure Kurlyk's feature macros.
if(TARGET kurlyk::kurlyk)
    message(FATAL_ERROR "Choose either the test host or an existing native target")
endif()
set(source "${PROXYQ_TEST_KURLYK_SOURCE_DIR}")
if(NOT EXISTS "${source}/include/kurlyk.hpp")
    message(FATAL_ERROR "Provide a local Kurlyk source checkout")
endif()
file(STRINGS "${source}/CMakeLists.txt" version REGEX "^project\\(kurlyk VERSION 1[.]2[.]1 ")
if(NOT version)
    message(FATAL_ERROR "This test host expects the qualified Kurlyk 1.2.1 source")
endif()
find_package(CURL REQUIRED)
add_library(kurlyk::kurlyk INTERFACE IMPORTED)
set_target_properties(kurlyk::kurlyk PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${source}/include"
    INTERFACE_COMPILE_DEFINITIONS "KURLYK_AUTO_INIT=0;KURLYK_HTTP_SUPPORT=1;KURLYK_AUTH_SUPPORT=0;KURLYK_OAUTH_SUPPORT=0;KURLYK_WEBSOCKET_SUPPORT=0"
    INTERFACE_LINK_LIBRARIES "CURL::libcurl;Threads::Threads")
