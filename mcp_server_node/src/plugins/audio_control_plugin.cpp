#include "mcp_server_node/plugins/audio_control_plugin.hpp"
#include "defination/volume_action.hpp"
#include "rclcpp/rclcpp.hpp"
#include "xiaocai_msgs/srv/get_volume.hpp"
#include "xiaocai_msgs/srv/set_volume.hpp"
#include <chrono>
#include <class_loader/register_macro.hpp>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
using namespace std::chrono_literals;
namespace {
using Json = nlohmann::json;
struct State {
  rclcpp::Client<xiaocai_msgs::srv::GetVolume>::SharedPtr get;
  rclcpp::Client<xiaocai_msgs::srv::SetVolume>::SharedPtr set;
};
std::string Result(const Json &value) { return value.dump(); }
std::string Invoke(State &context, const std::string &arguments,
                   const xiaocai_robot::CancellationToken &cancelled) {
  try {
    auto args = Json::parse(arguments);
    if (!args.is_object() || !args.contains("action") ||
        !args["action"].is_string())
      return Result({{"ok", false}, {"error", "invalid arguments"}});
    for (auto it = args.begin(); it != args.end(); ++it)
      if (it.key() != "action" && it.key() != "percent")
        return Result({{"ok", false}, {"error", "unexpected argument"}});
    auto action = args["action"].get<std::string>();
    auto *s = &context;
    if (action == "get") {
      if (args.contains("percent"))
        return Result(
            {{"ok", false}, {"error", "percent is only valid for set"}});
      if (!s->get->wait_for_service(1s))
        return Result({{"ok", false}, {"error", "volume service unavailable"}});
      auto f = s->get->async_send_request(
          std::make_shared<xiaocai_msgs::srv::GetVolume::Request>());
      auto until = std::chrono::steady_clock::now() + 3s;
      while (f.wait_for(100ms) != std::future_status::ready)
        if ((cancelled && cancelled()) ||
            std::chrono::steady_clock::now() >= until) {
          s->get->remove_pending_request(f);
          return Result({{"ok", false},
                         {"error", "volume query cancelled or timed out"}});
        }
      return Result({{"ok", true}, {"percent", f.get()->percent}});
    }
    xiaocai_robot::common::VolumeAction op;
    if (action == "up")
      op = xiaocai_robot::common::VolumeAction::Up;
    else if (action == "down")
      op = xiaocai_robot::common::VolumeAction::Down;
    else if (action == "set")
      op = xiaocai_robot::common::VolumeAction::Set;
    else
      return Result({{"ok", false}, {"error", "invalid action"}});
    if (action == "set") {
      if (!args.contains("percent") || !args["percent"].is_number_integer())
        return Result({{"ok", false}, {"error", "invalid percent"}});
      auto percent = args["percent"].get<std::int64_t>();
      if (percent < 0 || percent > 150)
        return Result({{"ok", false}, {"error", "invalid percent"}});
    } else if (args.contains("percent"))
      return Result(
          {{"ok", false}, {"error", "percent is only valid for set"}});
    if (!s->set->wait_for_service(1s))
      return Result({{"ok", false}, {"error", "volume service unavailable"}});
    auto request = std::make_shared<xiaocai_msgs::srv::SetVolume::Request>();
    request->action = static_cast<std::uint8_t>(op);
    if (action == "set")
      request->percent = args["percent"].get<int>();
    auto f = s->set->async_send_request(request);
    auto until = std::chrono::steady_clock::now() + 5s;
    while (f.wait_for(100ms) != std::future_status::ready)
      if ((cancelled && cancelled()) ||
          std::chrono::steady_clock::now() >= until) {
        s->set->remove_pending_request(f);
        return Result({{"ok", false},
                       {"error", "volume operation may have occurred; do not "
                                 "retry automatically"}});
      }
    auto response = f.get();
    return Result({{"ok", response->success},
                   {"percent", response->percent},
                   {"error", response->error}});
  } catch (...) {
    return Result(
        {{"ok", false},
         {"error", "volume request failed; do not retry automatically"}});
  }
}
} // namespace
namespace xiaocai_robot {
struct AudioControlPlugin::Impl {
  std::unique_ptr<State> state;
};
AudioControlPlugin::AudioControlPlugin() : impl_(std::make_unique<Impl>()) {}
AudioControlPlugin::~AudioControlPlugin() = default;
void AudioControlPlugin::Initialize(rclcpp::Node &node) {
  impl_->state = std::make_unique<State>();
  auto *s = impl_->state.get();
  auto *n = &node;
  s->get = n->create_client<xiaocai_msgs::srv::GetVolume>(
      "/xiaocai_robot/audio/get_volume");
  s->set = n->create_client<xiaocai_msgs::srv::SetVolume>(
      "/xiaocai_robot/audio/set_volume");
}
std::string AudioControlPlugin::Name() const { return "audio_control"; }
std::string AudioControlPlugin::Description() const {
  return "音频音量控制：get 查询，up/down 调整10，set 设置 percent 0至150。";
}
std::string AudioControlPlugin::InputSchema() const {
  return R"schema({"type":"object","properties":{"action":{"type":"string","enum":["get","up","down","set"]},"percent":{"type":"integer","minimum":0,"maximum":150}},"required":["action"],"additionalProperties":false})schema";
}
std::string AudioControlPlugin::Execute(const std::string &arguments,
                                        const CancellationToken &cancelled) {
  return Invoke(*impl_->state, arguments, cancelled);
}

} // namespace xiaocai_robot
CLASS_LOADER_REGISTER_CLASS(xiaocai_robot::AudioControlPlugin,
                            xiaocai_robot::McpPlugin)
