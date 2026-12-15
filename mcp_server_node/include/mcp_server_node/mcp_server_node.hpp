#pragma once

#include "common/node_readiness_publisher.hpp"
#include "mcp_server_node/mcp_server_config.hpp"

#include <map>
#include <memory>
#include <rclcpp/rclcpp.hpp>
#include <string>

namespace class_loader {
class ClassLoader;
}

namespace mcp {
struct RoleServer;
template <class Role> class RunningService;
} // namespace mcp

namespace xiaocai_robot {

class McpServerNode : public rclcpp::Node {
public:
  McpServerNode();
  ~McpServerNode() override;
  void StartServer();

private:
  using RunningServer = mcp::RunningService<mcp::RoleServer>;

  void ScanPlugins();

  McpServerConfig config_;
  common::NodeReadinessPublisher readiness_;
  std::map<std::string, std::shared_ptr<class_loader::ClassLoader>> plugins_;
  std::unique_ptr<RunningServer> server_;
  rclcpp::TimerBase::SharedPtr refresh_;
};

} // namespace xiaocai_robot
