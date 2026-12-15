#include "mcp_server_node/mcp_server_config.hpp"

#include <cstdint>
#include <stdexcept>

namespace xiaocai_robot {

McpServerConfig::McpServerConfig() : NodeConfigBase("mcp_server_node") {
  const auto section = Document()["server"];
  if (auto port = section["port"].value<std::int64_t>()) {
    if (*port < 1 || *port > 65535)
      throw std::runtime_error("Invalid MCP server port");
    settings_.port = static_cast<int>(*port);
  }
  if (auto path = section["plugin_directory"].value<std::string>())
    settings_.plugin_directory = *path;
}

} // namespace xiaocai_robot
