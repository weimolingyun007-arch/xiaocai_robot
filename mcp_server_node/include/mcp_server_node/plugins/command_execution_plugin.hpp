#pragma once
#include "mcp_server_node/mcp_plugin.hpp"
#include <memory>
namespace xiaocai_robot {
class CommandExecutionPlugin final : public McpPlugin {
public:
  CommandExecutionPlugin();
  ~CommandExecutionPlugin() override;
  void Initialize(rclcpp::Node &node) override;
  std::string Name() const override;
  std::string Description() const override;
  std::string InputSchema() const override;
  std::string Execute(const std::string &arguments,
                      const CancellationToken &cancelled) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
} // namespace xiaocai_robot
