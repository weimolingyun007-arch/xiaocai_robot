#pragma once
#include "mcp_server_node/mcp_plugin.hpp"
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
namespace xiaocai_robot {
class WeatherPlugin final : public McpPlugin {
public:
  using Cancelled = CancellationToken;
  using HttpGet =
      std::function<nlohmann::json(const std::string &, const Cancelled &)>;
  WeatherPlugin() = default;
  WeatherPlugin(std::string default_city, int timeout_seconds,
                HttpGet http_get = {});
  ~WeatherPlugin() override;
  void Initialize(rclcpp::Node &node) override;
  std::string Name() const override;
  std::string Description() const override;
  std::string InputSchema() const override;
  std::string Execute(const std::string &arguments_json,
                      const Cancelled &cancelled) override;
  // Supports an injectable HTTP transport.
  nlohmann::json Query(const std::string &city, int day_offset,
                       const Cancelled &cancelled = {}) const;

private:
  nlohmann::json RequestJson(const std::string &url,
                             const Cancelled &cancelled) const;
  std::string default_city_;
  int timeout_seconds_{8};
  HttpGet http_get_;
  bool curl_initialized_{false};
};
} // namespace xiaocai_robot
