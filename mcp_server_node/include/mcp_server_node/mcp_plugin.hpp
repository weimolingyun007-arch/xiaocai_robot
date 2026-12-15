#pragma once

#include <cstdint>
#include <functional>
#include <rclcpp/rclcpp.hpp>
#include <string>

// Version the C++ base type itself: incompatible interface revisions must use
// a new base type, so class_loader will not instantiate them as this base.
namespace xiaocai_robot {
using CancellationToken = std::function<bool()>;
class McpPlugin {
public:
  static constexpr std::uint32_t kInterfaceVersion = 1;
  virtual ~McpPlugin() = default;
  virtual std::uint32_t InterfaceVersion() const { return kInterfaceVersion; }
  virtual void Initialize(rclcpp::Node &node) = 0;
  virtual std::string Name() const = 0;
  virtual std::string Description() const = 0;
  virtual std::string InputSchema() const = 0;
  virtual std::string Execute(const std::string &arguments_json,
                              const CancellationToken &cancelled) = 0;
};
} // namespace xiaocai_robot
