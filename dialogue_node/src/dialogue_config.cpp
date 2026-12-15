#include "dialogue_node/dialogue_config.hpp"
#include <filesystem>

namespace xiaocai_robot {

DialogueConfig::DialogueConfig() : NodeConfigBase("dialogue_node") {
  const auto *section = Document()["dialogue"].as_table();
  if (!section)
    return;
  if (auto value = (*section)["local_api_url"].value<std::string>())
    settings_.local_api_url = *value;
  if (auto value = (*section)["local_model"].value<std::string>())
    settings_.local_model = *value;
  if (auto value =
          (*section)["local_connect_timeout_seconds"].value<std::int64_t>();
      value && *value >= 1 && *value <= 30)
    settings_.local_connect_timeout_seconds = static_cast<std::int32_t>(*value);
  if (auto value = (*section)["local_timeout_seconds"].value<std::int64_t>();
      value && *value >= 1 && *value <= 120)
    settings_.local_timeout_seconds = static_cast<std::int32_t>(*value);
  if (auto value = (*section)["local_max_tokens"].value<std::int64_t>();
      value && *value >= 32 && *value <= 2048)
    settings_.local_max_tokens = static_cast<std::int32_t>(*value);
  if (auto value = (*section)["api_url"].value<std::string>())
    settings_.api_url = *value;
  if (auto value = (*section)["model"].value<std::string>())
    settings_.model = *value;
  if (auto value = (*section)["mcp_enabled"].value<bool>())
    settings_.mcp_enabled = *value;
  if (auto value = (*section)["mcp_url"].value<std::string>())
    settings_.mcp_url = *value;
  if (const auto *servers = Document()["mcp"]["servers"].as_table()) {
    for (const auto &[name, value] : *servers) {
      const auto *table = value.as_table();
      if (!table || !(*table)["enabled"].value_or(true))
        continue;
      auto url = (*table)["url"].value<std::string>();
      const auto *allowed = (*table)["tools"].as_array();
      if (!url || url->empty() || !allowed)
        continue;
      McpServerSettings server{std::string(name.str()), *url, {}};
      for (const auto &item : *allowed)
        if (auto tool = item.value<std::string>())
          server.tools.push_back(*tool);
      if (!server.tools.empty())
        settings_.mcp_servers.push_back(std::move(server));
    }
  }
}

} // namespace xiaocai_robot
