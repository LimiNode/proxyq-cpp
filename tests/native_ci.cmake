cmake_minimum_required(VERSION 3.21)

function(run)
    execute_process(COMMAND ${ARGV} COMMAND_ERROR_IS_FATAL ANY)
endfunction()

get_filename_component(source "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(work "${source}/tmp/agent-work")
set(sdk "${work}/prefix")
set(common -G "${GENERATOR}" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=${sdk}")

run("${CMAKE_COMMAND}" -S "${work}/json" -B "${work}/build-json" ${common}
    -DJSON_BuildTests=OFF -DJSON_Install=ON)
run("${CMAKE_COMMAND}" --install "${work}/build-json" --config Release)
if(CMAKE_HOST_WIN32)
    # Both Windows compilers build the same static Schannel client.
    run("${CMAKE_COMMAND}" -S "${work}/curl" -B "${work}/build-curl" ${common}
        -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON
        -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DHTTP_ONLY=ON
        -DCURL_USE_SCHANNEL=ON -DCURL_USE_OPENSSL=OFF -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF
        -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF)
    run("${CMAKE_COMMAND}" --build "${work}/build-curl" --config Release --parallel 2)
    run("${CMAKE_COMMAND}" --install "${work}/build-curl" --config Release)
    set(host "-DPROXYQ_TEST_KURLYK_SOURCE_DIR=${work}/kurlyk")
else()
    run("${CMAKE_COMMAND}" -S "${work}/kurlyk" -B "${work}/build-kurlyk" ${common}
        -DKURLYK_ALLOW_DOWNLOADS=OFF -DKURLYK_USE_FALLBACK_ASIO=ON -DKURLYK_BUILD_EXAMPLES=OFF)
    run("${CMAKE_COMMAND}" --install "${work}/build-kurlyk" --config Release)
    set(host "-DKURLYK_ASIO_INCLUDE_DIR=${work}/kurlyk/external/asio/include")
endif()

run("${CMAKE_COMMAND}" -S "${source}" -B "${work}/native" -G "${GENERATOR}" -DCMAKE_BUILD_TYPE=Release
    -DPROXYQ_BUILD_PROVIDERS=ON -DPROXYQ_ENABLE_KURLYK=ON "-DCMAKE_PREFIX_PATH=${sdk}" ${host})
run("${CMAKE_COMMAND}" --build "${work}/native" --config Release --parallel 2)
run("${CMAKE_CTEST_COMMAND}" --test-dir "${work}/native" -C Release --output-on-failure)
