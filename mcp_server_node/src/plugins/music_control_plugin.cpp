#include "mcp_server_node/plugins/music_control_plugin.hpp"
#include "defination/music_action.hpp"
#include "defination/music_state.hpp"
#include "rclcpp/rclcpp.hpp"
#include "xiaocai_msgs/msg/music_command.hpp"
#include "xiaocai_msgs/msg/music_state.hpp"
#include <atomic>
#include <chrono>
#include <class_loader/register_macro.hpp>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
using namespace std::chrono_literals;
namespace {
using Json = nlohmann::json;
using namespace xiaocai_robot::common;
struct Pending {
  MusicState expected{MusicState::Stopped};
  bool done{false};
  xiaocai_msgs::msg::MusicState result;
};
struct State {
  rclcpp::Node *node{};
  rclcpp::Publisher<xiaocai_msgs::msg::MusicCommand>::SharedPtr pub;
  rclcpp::Subscription<xiaocai_msgs::msg::MusicState>::SharedPtr sub;
  xiaocai_msgs::msg::MusicState latest;
  std::chrono::steady_clock::time_point received{};
  std::mutex mutex;
  std::condition_variable cv;
  std::unordered_map<std::uint64_t, Pending> pending;
  std::atomic<std::uint64_t> next{static_cast<std::uint64_t>(
      std::chrono::system_clock::now().time_since_epoch().count())};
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
      if (it.key() != "action" && it.key() != "query")
        return Result({{"ok", false}, {"error", "invalid arguments"}});
    const auto action = args["action"].get<std::string>();
    if (action == "status") {
      if (args.contains("query"))
        return Result(
            {{"ok", false}, {"error", "query is only valid for play"}});
      auto *state = &context;
      std::lock_guard<std::mutex> lock(state->mutex);
      if (state->received == std::chrono::steady_clock::time_point{} ||
          std::chrono::steady_clock::now() - state->received > 3s)
        return Result({{"ok", false}, {"error", "music state unavailable"}});
      const auto &v = state->latest;
      return Result({{"ok", true},
                     {"state", v.state},
                     {"title", v.title},
                     {"song_id", v.song_id},
                     {"position_seconds", v.position_seconds},
                     {"duration_seconds", v.duration_seconds},
                     {"state_labels",
                      {{"0", "stopped"},
                       {"1", "searching"},
                       {"2", "playing"},
                       {"3", "paused"},
                       {"4", "error"}}}});
    }
    MusicAction op;
    if (action == "play")
      op = MusicAction::Play;
    else if (action == "pause")
      op = MusicAction::Pause;
    else if (action == "resume")
      op = MusicAction::Resume;
    else if (action == "stop")
      op = MusicAction::Stop;
    else if (action == "next")
      op = MusicAction::Next;
    else if (action == "previous")
      op = MusicAction::Previous;
    else
      return Result({{"ok", false}, {"error", "invalid music action"}});
    if ((action == "play" &&
         (!args.contains("query") || !args["query"].is_string() ||
          args["query"].get<std::string>().empty() ||
          args["query"].get<std::string>().size() > 512)) ||
        (action != "play" && args.contains("query")))
      return Result({{"ok", false}, {"error", "invalid query"}});
    auto *state = &context;
    const auto id = ++state->next;
    xiaocai_msgs::msg::MusicCommand command;
    command.timestamp = state->node->now();
    command.action = static_cast<std::uint8_t>(op);
    command.request_id = id;
    if (action == "play")
      command.query = args["query"].get<std::string>();
    const auto expected = action == "stop"    ? MusicState::Stopped
                          : action == "pause" ? MusicState::Paused
                                              : MusicState::Playing;
    std::unique_lock<std::mutex> lock(state->mutex);
    Pending entry;
    entry.expected = expected;
    state->pending.emplace(id, std::move(entry));
    state->pub->publish(command);
    const auto deadline = std::chrono::steady_clock::now() + 40s;
    while (!state->pending.at(id).done && !(cancelled && cancelled()) &&
           std::chrono::steady_clock::now() < deadline)
      state->cv.wait_for(lock, 100ms);
    auto pending = state->pending.at(id);
    state->pending.erase(id);
    if (!pending.done)
      return Result(
          {{"ok", false},
           {"error", "music response unavailable; execution may still be "
                     "pending, do not retry automatically"}});
    if (pending.result.state == static_cast<std::uint8_t>(MusicState::Error))
      return Result({{"ok", false}, {"error", pending.result.error}});
    if (pending.result.state != static_cast<std::uint8_t>(expected))
      return Result({{"ok", false}, {"error", "unexpected music state"}});
    return Result({{"ok", true},
                   {"state", pending.result.state},
                   {"title", pending.result.title}});
  } catch (...) {
    return Result(
        {{"ok", false},
         {"error", "music command failed; do not retry automatically"}});
  }
}
} // namespace
namespace xiaocai_robot {
struct MusicControlPlugin::Impl {
  std::unique_ptr<State> state;
};
MusicControlPlugin::MusicControlPlugin() : impl_(std::make_unique<Impl>()) {}
MusicControlPlugin::~MusicControlPlugin() = default;
void MusicControlPlugin::Initialize(rclcpp::Node &node) {
  impl_->state = std::make_unique<State>();
  auto *s = impl_->state.get();
  s->node = &node;
  s->pub = s->node->create_publisher<xiaocai_msgs::msg::MusicCommand>(
      "/xiaocai_robot/music/command", 10);
  s->sub = s->node->create_subscription<xiaocai_msgs::msg::MusicState>(
      "/xiaocai_robot/music/state", rclcpp::QoS(1).transient_local(),
      [s](xiaocai_msgs::msg::MusicState::SharedPtr message) {
        std::lock_guard<std::mutex> lock(s->mutex);
        s->latest = *message;
        s->received = std::chrono::steady_clock::now();
        auto it = s->pending.find(message->request_id);
        if (it == s->pending.end())
          return;
        auto state = static_cast<MusicState>(message->state);
        if (state == it->second.expected || state == MusicState::Error) {
          it->second.result = *message;
          it->second.done = true;
          s->cv.notify_all();
        }
      });
}
std::string MusicControlPlugin::Name() const { return "music_control"; }
std::string MusicControlPlugin::Description() const {
  return "查询和控制音乐：status 查询状态；play 需要 "
         "query；pause、resume、stop、next、previous 控制播放。";
}
std::string MusicControlPlugin::InputSchema() const {
  return R"schema({"type":"object","properties":{"action":{"type":"string","enum":["status","play","pause","resume","stop","next","previous"]},"query":{"type":"string","maxLength":512}},"required":["action"],"additionalProperties":false})schema";
}
std::string MusicControlPlugin::Execute(const std::string &arguments,
                                        const CancellationToken &cancelled) {
  return Invoke(*impl_->state, arguments, cancelled);
}

} // namespace xiaocai_robot
CLASS_LOADER_REGISTER_CLASS(xiaocai_robot::MusicControlPlugin,
                            xiaocai_robot::McpPlugin)
