#pragma once
#include <memory>
#include <string>
#include <vector>

namespace xiaocai_robot {
struct McpToolDescription {
  std::string name;
  std::string description;
  std::string schema_json;
};
class McpClientManager {
public:
  explicit McpClientManager(std::string endpoint, int timeout_seconds = 50);
  ~McpClientManager();
  std::vector<McpToolDescription> Tools();
  std::string Call(const std::string &name, const std::string &arguments_json);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
} // namespace xiaocai_robot
