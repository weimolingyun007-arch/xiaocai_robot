#pragma once

#include "common/node_config_base.hpp"

#include <filesystem>
#include <string>

namespace xiaocai_robot {

struct IntentSettings {
  bool feedback_collection_enabled{true};
  std::string feedback_database_path{
      "/userdata/config/intent_node/intent_feedback.sqlite3"};
  std::string api_url{"http://127.0.0.1:8083/v1/chat/completions"};
  std::string model{"xiaocai-intent"};
  int timeout_seconds{12};
  std::string mcp_url{"http://127.0.0.1:8091/mcp"};
};

class IntentConfig : public NodeConfigBase {
public:
  IntentConfig();
  explicit IntentConfig(std::filesystem::path config_path);

  const IntentSettings &Settings() const noexcept { return settings_; }

private:
  void LoadSettings();

  IntentSettings settings_;
};

} // namespace xiaocai_robot
