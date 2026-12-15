#pragma once

#include "common/node_config_base.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace xiaocai_robot {

struct McpServerSettings {
  std::string name;
  std::string url;
  std::vector<std::string> tools;
};

struct DialogueSettings {
  std::string local_api_url{"http://10.70.51.222:8081/v1/chat/completions"};
  std::string local_model{"gemma4-e4b"};
  std::int32_t local_connect_timeout_seconds{2};
  std::int32_t local_timeout_seconds{45};
  std::int32_t local_max_tokens{256};
  std::string api_url{"https://api.deepseek.com/chat/completions"};
  std::string model{"deepseek-flash"};
  bool mcp_enabled{false};
  std::string mcp_url{"http://127.0.0.1:8091/mcp"};
  std::vector<McpServerSettings> mcp_servers;
};

class DialogueConfig : public NodeConfigBase {
public:
  DialogueConfig();
  const DialogueSettings &Settings() const noexcept { return settings_; }

private:
  DialogueSettings settings_;
};

} // namespace xiaocai_robot
