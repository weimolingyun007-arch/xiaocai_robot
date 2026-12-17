#include "common/mcp_client_manager.hpp"
#include "cxxmcp/peer.hpp"
#include "cxxmcp/service.hpp"
#include <chrono>
#include <optional>
#include <stdexcept>
#include <utility>

namespace xiaocai_robot {
struct McpClientManager::Impl {
  Impl(std::string url, int timeout)
      : endpoint(std::move(url)), timeout_seconds(timeout) {}
  std::string endpoint;
  int timeout_seconds;
  std::optional<mcp::RunningService<mcp::RoleClient>> connection;
  void Connect() {
    if (connection)
      return;
    mcp::client::Client::StreamableHttpEndpoint options;
    options.uri = endpoint;
    options.timeout = std::chrono::seconds(timeout_seconds);
    auto peer =
        mcp::ClientPeer::builder().streamable_http(std::move(options)).build();
    if (!peer)
      throw std::runtime_error(peer.error().message);
    auto service = mcp::serve(std::move(*peer));
    if (!service)
      throw std::runtime_error(service.error().message);
    auto init = service->peer().initialize();
    if (!init)
      throw std::runtime_error(init.error().message);
    auto ready = service->peer().notify_initialized();
    if (!ready)
      throw std::runtime_error(ready.error().message);
    connection.emplace(std::move(*service));
  }
};
McpClientManager::McpClientManager(std::string endpoint, int timeout_seconds)
    : impl_(std::make_unique<Impl>(std::move(endpoint), timeout_seconds)) {}
McpClientManager::~McpClientManager() = default;
std::vector<McpToolDescription> McpClientManager::Tools() {
  impl_->Connect();
  auto tools = impl_->connection->peer().list_all_tools();
  if (!tools) {
    impl_->connection.reset();
    throw std::runtime_error(tools.error().message);
  }
  std::vector<McpToolDescription> result;
  for (const auto &tool : *tools)
    result.push_back({tool.name, tool.description, tool.input_schema.dump()});
  return result;
}
std::string McpClientManager::Call(const std::string &name,
                                   const std::string &arguments_json) {
  impl_->Connect();
  auto args = mcp::protocol::Json::parse(arguments_json);
  auto result = impl_->connection->peer().call_tool(name, args);
  if (!result) {
    impl_->connection.reset();
    throw std::runtime_error(result.error().message);
  }
  if (result->structured_content)
    return result->structured_content->dump();
  if (result->content.size() == 1 && result->content[0].type == "text")
    return result->content[0].text;
  throw std::runtime_error(result->is_error_result()
                               ? "MCP tool returned an error"
                               : "MCP tool returned unsupported content");
}
} // namespace xiaocai_robot
