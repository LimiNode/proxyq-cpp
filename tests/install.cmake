function(run)
    execute_process(COMMAND ${ARGV} COMMAND_ERROR_IS_FATAL ANY)
endfunction()

string(RANDOM LENGTH 8 ALPHABET abcdef0123456789 id)
set(work "${ROOT}/consumer-${id}")
set(sdk "${work}/relocated sdk")
run("${CMAKE_COMMAND}" --install "${ROOT}" --config "${CONFIG}" --prefix "${work}/stage")
file(RENAME "${work}/stage" "${sdk}")
if(PLATFORM)
    set(arch -A "${PLATFORM}")
endif()
run("${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}/consumer" -B "${work}/app"
    -G "${GENERATOR}" ${arch} "-DCMAKE_CXX_COMPILER=${COMPILER}" "-DCMAKE_BUILD_TYPE=${CONFIG}"
    "-DDEPENDENCIES=${ROOT}/consumer-deps.cmake" "-DCMAKE_PREFIX_PATH=${sdk}" "-DEXPECTED_INCLUDE=${sdk}/${INCLUDEDIR}"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF)
run("${CMAKE_COMMAND}" --build "${work}/app" --config "${CONFIG}")
run("${CMAKE_CTEST_COMMAND}" --test-dir "${work}/app" -C "${CONFIG}" --output-on-failure)
