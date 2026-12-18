cmake_minimum_required(VERSION 3.16)
project(RentHub LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
# Small built-in MySQL/MariaDB client used to talk to XAMPP (no extra driver to install).
add_library(renthub_mysql STATIC src/storage/mysql/MySqlConnection.cpp)
target_link_libraries(renthub_mysql PUBLIC OpenSSL::Crypto)
if(WIN32)
    target_link_libraries(renthub_mysql PUBLIC ws2_32)
endif()
add_executable(renthub src/main.cpp)
target_link_libraries(renthub PRIVATE OpenSSL::Crypto renthub_mysql)
enable_testing()
add_executable(pattern_tests tests/pattern_tests.cpp)
target_include_directories(pattern_tests PRIVATE src)
add_test(NAME rental_patterns COMMAND pattern_tests)
add_executable(access_pattern_tests tests/access_pattern_tests.cpp)
target_include_directories(access_pattern_tests PRIVATE src)
target_link_libraries(access_pattern_tests PRIVATE OpenSSL::Crypto)
add_test(NAME access_patterns COMMAND access_pattern_tests)
add_executable(milestone_tests tests/milestone_tests.cpp)
target_include_directories(milestone_tests PRIVATE src)
target_link_libraries(milestone_tests PRIVATE OpenSSL::Crypto)
add_test(NAME booking_deadline_and_billing COMMAND milestone_tests)

find_package(Threads REQUIRED)
add_executable(renthub_web src/web/main.cpp)
target_include_directories(renthub_web PRIVATE third_party/cpp-httplib)
target_link_libraries(renthub_web PRIVATE OpenSSL::Crypto Threads::Threads renthub_mysql)
if(WIN32)
    target_link_libraries(renthub_web PRIVATE ws2_32)
endif()
add_custom_command(TARGET renthub_web POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/public" "$<TARGET_FILE_DIR:renthub_web>/public")

# Test helper: runs one SQL statement against XAMPP so the acceptance tests can set up and drop databases.
add_executable(renthub_test_sql tests/sql_helper.cpp)
target_include_directories(renthub_test_sql PRIVATE src)
target_link_libraries(renthub_test_sql PRIVATE renthub_mysql)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME terminal_acceptance
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/terminal_acceptance.py"
            "$<TARGET_FILE:renthub>" "$<TARGET_FILE:renthub_test_sql>")
    add_test(NAME web_acceptance
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_acceptance.py"
            "$<TARGET_FILE:renthub>" "$<TARGET_FILE:renthub_web>" "$<TARGET_FILE:renthub_test_sql>")
endif()
