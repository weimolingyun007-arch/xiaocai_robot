cmake_minimum_required(VERSION 3.16)
project(intent_node LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(ament_cmake REQUIRED)
find_package(ament_index_cpp REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_msgs REQUIRED)
find_package(xiaocai_msgs REQUIRED)
find_package(Threads REQUIRED)
set(VENDOR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty")
set(COMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../common")
set(CXXMCP_ENABLE_HTTP ON CACHE BOOL "" FORCE)
set(CXXMCP_ENABLE_OPENSSL ON CACHE BOOL "" FORCE)
set(CXXMCP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CXXMCP_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${VENDOR_DIR}/cxxmcp" "${CMAKE_CURRENT_BINARY_DIR}/cxxmcp" EXCLUDE_FROM_ALL)
add_library(mcp_client_bridge STATIC "${COMMON_DIR}/src/mcp_client_manager.cpp")
target_include_directories(mcp_client_bridge BEFORE PRIVATE "${VENDOR_DIR}/cxxmcp/third_party" "${COMMON_DIR}/include")
target_link_libraries(mcp_client_bridge PRIVATE cxxmcp::service)
include_directories(
  include
  "${VENDOR_DIR}"
  "${VENDOR_DIR}/spdlog-1.17.0/include"
  "${VENDOR_DIR}/tomlplusplus-3.4.0/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../common/include")
add_executable(intent_node
  src/main.cpp
  src/intent_model.cpp
  src/intent_config.cpp
  src/intent_feedback_store.cpp
  src/intent_node.cpp
  "${COMMON_DIR}/src/node_config_base.cpp"
  "${COMMON_DIR}/src/log_manager.cpp")
# ROS links against a different system spdlog version.
target_compile_options(intent_node PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
ament_target_dependencies(intent_node ament_index_cpp rclcpp std_msgs xiaocai_msgs)
if(CMAKE_SYSROOT)
  set(CURL_LIBRARY "${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu/libcurl.so.4")
else()
  find_library(CURL_LIBRARY NAMES curl libcurl.so.4 REQUIRED)
endif()
target_link_libraries(intent_node Threads::Threads sqlite3 mcp_client_bridge "${CURL_LIBRARY}")
install(TARGETS intent_node DESTINATION lib/${PROJECT_NAME})
install(DIRECTORY config DESTINATION share/${PROJECT_NAME})
ament_package()
