#include "mcp_server_node/mcp_server_node.hpp"

#include "common/logger.hpp"
#include "cxxmcp/service.hpp"
#include "mcp_server_node/mcp_plugin.hpp"

#include <chrono>
#include <class_loader/class_loader.hpp>
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace xiaocai_robot {
namespace {

using namespace std::chrono_literals;
using Json = mcp::protocol::Json;

struct Plugin {
  // The tool must be destroyed before the loader unloads its library.
  std::shared_ptr<class_loader::ClassLoader> loader;
  std::shared_ptr<McpPlugin> tool;
};

} // namespace

McpServerNode::McpServerNode()
    : Node("mcp_server_node"), readiness_(*this, "mcp_server_node") {
  LogManager::GetInstance().Initialize("mcp_server_node", config_.Logging());
}

McpServerNode::~McpServerNode() {
  refresh_.reset();
  if (server_)
    (void)server_->stop();
}

void McpServerNode::StartServer() {
  const auto port = config_.Settings().port;
  ::mcp::transport::StreamableHttpServerTransportOptions options;
  options.listen_host = "127.0.0.1";
  options.listen_port = port;
  options.path = "/mcp";
  options.read_timeout = 50s;
  options.write_timeout = 50s;
  options.allowed_origins = {"http://127.0.0.1:" + std::to_string(port)};
  ::mcp::protocol::ServerCapabilities capabilities;
  capabilities.tools.enabled = true;
  capabilities.tools.list_changed = true;
  auto server = ::mcp::ServerPeer::builder()
                    .name("xiaocai")
                    .version("0.1.0")
                    .capabilities(std::move(capabilities))
                    .streamable_http(std::move(options))
                    .build();
  if (!server)
    throw std::runtime_error("Cannot create MCP server: " +
                             server.error().message);
  auto running = ::mcp::serve(std::move(*server));
  if (!running)
    throw std::runtime_error("Cannot start MCP server: " +
                             running.error().message);
  running->wait_until_ready();

  server_ = std::make_unique<RunningServer>(std::move(*running));
  ScanPlugins();
  refresh_ = create_wall_timer(5s, [this] { ScanPlugins(); });
  readiness_.MarkReady();
}

void McpServerNode::ScanPlugins() {
  auto &peer = server_->peer();
  std::error_code ec;
  const std::filesystem::path directory(config_.Settings().plugin_directory);
  if (!std::filesystem::is_directory(directory, ec))
    return;
  for (const auto &entry : std::filesystem::directory_iterator(directory, ec)) {
    if (ec)
      break;
    if (!entry.is_regular_file(ec) || entry.path().extension() != ".so")
      continue;
    const auto path = entry.path().string();
    if (plugins_.count(path))
      continue;
    try {
      auto loader = std::make_shared<class_loader::ClassLoader>(path);
      const auto classes = loader->getAvailableClasses<McpPlugin>();
      if (classes.empty()) {
        LOG_WARN("No compatible MCP plugin classes in {}", path);
        continue;
      }
      bool registered = false;
      for (const auto &class_name : classes) {
        try {
          auto plugin = std::make_shared<Plugin>();
          plugin->loader = loader;
          plugin->tool = loader->createInstance<McpPlugin>(class_name);
          if (plugin->tool->InterfaceVersion() != McpPlugin::kInterfaceVersion)
            throw std::runtime_error("unsupported MCP tool interface version");
          plugin->tool->Initialize(*this);
          auto name = plugin->tool->Name();
          auto schema = Json::parse(plugin->tool->InputSchema());
          if (name.empty() || !schema.is_object())
            throw std::runtime_error("invalid tool name or schema");
          auto definition = ::mcp::protocol::tool_definition(name)
                                .description(plugin->tool->Description())
                                .input_schema(std::move(schema))
                                .build();
          auto added = peer.server().tools().add(
              std::move(definition),
              [plugin](const ::mcp::server::ToolContext &context)
                  -> ::mcp::core::Result<::mcp::protocol::ToolResult> {
                try {
                  const CancellationToken cancelled = [&context] {
                    return context.cancelled();
                  };
                  auto value = plugin->tool->Execute(context.arguments.dump(),
                                                     cancelled);
                  if (value.size() > 1024 * 1024)
                    return ::mcp::protocol::ToolResult::error_text(
                        "plugin result too large");
                  auto result = Json::parse(value, nullptr, false);
                  if (!result.is_object())
                    return ::mcp::protocol::ToolResult::error_text(
                        "invalid plugin result");
                  auto reply = ::mcp::protocol::ToolResult::text(result.dump());
                  reply.is_error = !result.value("ok", false);
                  return reply;
                } catch (const std::exception &error) {
                  return ::mcp::protocol::ToolResult::error_text(error.what());
                } catch (...) {
                  return ::mcp::protocol::ToolResult::error_text(
                      "plugin execution failed");
                }
              });
          if (!added) {
            LOG_WARN("MCP plugin {} rejected: {}", path, added.error().message);
            continue;
          }
          registered = true;
          (void)peer.notify_tool_list_changed();
          LOG_INFO("Registered MCP plugin {} from {} ({} tools)", name, path,
                   peer.list_tools().size());
        } catch (const std::exception &error) {
          LOG_WARN("MCP plugin class {} from {} failed: {}", class_name, path,
                   error.what());
        }
      }
      if (registered)
        plugins_.emplace(path, std::move(loader));
    } catch (const std::exception &error) {
      LOG_WARN("Cannot load MCP plugin {}: {}", path, error.what());
    }
  }
}

} // namespace xiaocai_robot
