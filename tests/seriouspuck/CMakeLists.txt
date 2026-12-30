# Host unit tests for the SeriousPuck code (UART protocol, Steam Controller mapper, settings,
# Xbox One GIP device and host). No Arduino SDK or hardware needed:
#   make xs-test
cmake_minimum_required(VERSION 3.16)
project(seriouspuck_tests LANGUAGES CXX)
enable_testing()

set(SP_SRC ${CMAKE_CURRENT_LIST_DIR}/../../OpenPuck/src)
add_library(seriouspuck_core STATIC
    ${SP_SRC}/seriouspuck/build_stamp.cpp
    ${SP_SRC}/seriouspuck/protocol.cpp
    ${SP_SRC}/seriouspuck/mapper.cpp
    ${SP_SRC}/seriouspuck/xgip_protocol.cpp
    ${SP_SRC}/seriouspuck/gip.cpp
    ${SP_SRC}/seriouspuck/rumble.cpp
    ${SP_SRC}/seriouspuck/xs_settings.cpp)
target_include_directories(seriouspuck_core PUBLIC ${SP_SRC})
target_compile_features(seriouspuck_core PUBLIC cxx_std_17)
target_compile_options(seriouspuck_core PRIVATE -Wall -Wextra -Wpedantic)

foreach(name protocol mapper gip rumble xs_settings)
    add_executable(${name}_test ${name}_test.cpp)
    target_link_libraries(${name}_test PRIVATE seriouspuck_core)
    target_compile_options(${name}_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME ${name} COMMAND ${name}_test)
endforeach()
