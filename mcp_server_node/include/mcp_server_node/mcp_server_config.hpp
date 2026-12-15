#pragma once

#include "common/node_config_base.hpp"

#include <string>

namespace xiaocai_robot {

struct McpServerSettings {
  int port{8091};
  std::string plugin_directory{
      "/home/lckfb/xiaocai_robot/plugins/mcp_server_node"};
};

class McpServerConfig : public NodeConfigBase {
public:
  McpServerConfig();
  const McpServerSettings &Settings() const noexcept { return settings_; }

private:
  McpServerSettings settings_;
};

} // namespace xiaocai_robot
