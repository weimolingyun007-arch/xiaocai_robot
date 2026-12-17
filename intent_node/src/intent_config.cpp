#include "intent_node/intent_config.hpp"

#include <utility>

namespace xiaocai_robot {

IntentConfig::IntentConfig() : NodeConfigBase("intent_node") { LoadSettings(); }

IntentConfig::IntentConfig(std::filesystem::path config_path)
    : NodeConfigBase(std::move(config_path)) {
  LoadSettings();
}

void IntentConfig::LoadSettings() {
  const auto *model = Document()["local_model"].as_table();
  if (model) {
    if (auto value = (*model)["api_url"].value<std::string>();
        value && !value->empty())
      settings_.api_url = *value;
    if (auto value = (*model)["model"].value<std::string>();
        value && !value->empty())
      settings_.model = *value;
    if (auto value = (*model)["timeout_seconds"].value<int>();
        value && *value >= 1 && *value <= 60)
      settings_.timeout_seconds = *value;
    if (auto value = (*model)["mcp_url"].value<std::string>();
        value && !value->empty())
      settings_.mcp_url = *value;
  }

  const auto *section = Document()["intent_feedback"].as_table();
  if (!section)
    return;

  if (auto value = (*section)["enabled"].value<bool>())
    settings_.feedback_collection_enabled = *value;
  if (auto value = (*section)["database_path"].value<std::string>();
      value && !value->empty())
    settings_.feedback_database_path = *value;
}

} // namespace xiaocai_robot
