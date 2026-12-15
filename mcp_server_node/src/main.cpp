#include "common/logger.hpp"
#include "mcp_server_node/mcp_server_node.hpp"

#include <exception>
#include <memory>
#include <rclcpp/rclcpp.hpp>

int main(int argc, char **argv) {
  rclcpp::init(argc, argv);
  try {
    auto node = std::make_shared<xiaocai_robot::McpServerNode>();
    node->StartServer();
    rclcpp::spin(node);
  } catch (const std::exception &error) {
    LOG_ERROR("MCP server failed: {}", error.what());
    rclcpp::shutdown();
    return 1;
  }
  rclcpp::shutdown();
  return 0;
}
