#include "mcp_server_node/plugins/memory_plugin.hpp"
#include "defination/memory_operation.hpp"
#include "rclcpp/rclcpp.hpp"
#include "xiaocai_msgs/msg/memory_command.hpp"
#include "xiaocai_msgs/msg/memory_result.hpp"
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
using xiaocai_robot::common::MemoryOperation;
struct Pending {
  bool done{false};
  xiaocai_msgs::msg::MemoryResult value;
};
struct State {
  rclcpp::Node *node{};
  rclcpp::Publisher<xiaocai_msgs::msg::MemoryCommand>::SharedPtr pub;
  rclcpp::Subscription<xiaocai_msgs::msg::MemoryResult>::SharedPtr sub;
  std::mutex mutex;
  std::condition_variable cv;
  std::unordered_map<std::string, Pending> pending;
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
      if (it.key() != "action" && it.key() != "content" &&
          it.key() != "delay_seconds")
        return Result({{"ok", false}, {"error", "invalid arguments"}});
    auto action = args["action"].get<std::string>();
    MemoryOperation op;
    if (action == "save")
      op = MemoryOperation::SaveFact;
    else if (action == "forget")
      op = MemoryOperation::ForgetFact;
    else if (action == "list")
      op = MemoryOperation::ListFacts;
    else if (action == "remind")
      op = MemoryOperation::AddReminder;
    else
      return Result({{"ok", false}, {"error", "invalid memory action"}});
    if (action == "list") {
      if (args.size() != 1)
        return Result({{"ok", false}, {"error", "invalid arguments"}});
    } else if (!args.contains("content") || !args["content"].is_string() ||
               args["content"].get<std::string>().empty() ||
               args["content"].get<std::string>().size() > 1024)
      return Result({{"ok", false}, {"error", "invalid content"}});
    if (action == "remind") {
      if (!args.contains("delay_seconds") ||
          !args["delay_seconds"].is_number_integer())
        return Result({{"ok", false}, {"error", "invalid delay"}});
      auto delay = args["delay_seconds"].get<std::int64_t>();
      if (delay < 1 || delay > 2592000)
        return Result({{"ok", false}, {"error", "invalid delay"}});
    } else if (args.contains("delay_seconds"))
      return Result({{"ok", false}, {"error", "invalid delay"}});
    auto *s = &context;
    auto id = "mcp-" + std::to_string(++s->next);
    xiaocai_msgs::msg::MemoryCommand command;
    command.timestamp = s->node->now();
    command.request_id = id;
    command.operation = static_cast<std::uint8_t>(op);
    if (action != "list")
      command.content = args["content"].get<std::string>();
    if (action == "remind")
      command.delay_seconds = args["delay_seconds"].get<int>();
    std::unique_lock<std::mutex> lock(s->mutex);
    s->pending.emplace(id, Pending{});
    s->pub->publish(command);
    auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!s->pending.at(id).done && !(cancelled && cancelled()) &&
           std::chrono::steady_clock::now() < deadline)
      s->cv.wait_for(lock, 100ms);
    auto pending = s->pending.at(id);
    s->pending.erase(id);
    if (!pending.done)
      return Result({{"ok", false},
                     {"error", "memory response unavailable; execution may "
                               "have occurred, do not retry automatically"}});
    const auto &v = pending.value;
    return Result({{"ok", v.ok},
                   {"error", v.error},
                   {"facts", v.facts},
                   {"content", v.content},
                   {"deleted", v.deleted},
                   {"enabled", v.enabled}});
  } catch (...) {
    return Result(
        {{"ok", false},
         {"error", "memory operation failed; do not retry automatically"}});
  }
}
} // namespace
namespace xiaocai_robot {
struct MemoryPlugin::Impl {
  std::unique_ptr<State> state;
};
MemoryPlugin::MemoryPlugin() : impl_(std::make_unique<Impl>()) {}
MemoryPlugin::~MemoryPlugin() = default;
void MemoryPlugin::Initialize(rclcpp::Node &node) {
  impl_->state = std::make_unique<State>();
  auto *s = impl_->state.get();
  s->node = &node;
  s->pub = s->node->create_publisher<xiaocai_msgs::msg::MemoryCommand>(
      "/xiaocai_robot/memory/command", 10);
  s->sub = s->node->create_subscription<xiaocai_msgs::msg::MemoryResult>(
      "/xiaocai_robot/memory/result", 10,
      [s](xiaocai_msgs::msg::MemoryResult::SharedPtr msg) {
        std::lock_guard<std::mutex> lock(s->mutex);
        auto it = s->pending.find(msg->request_id);
        if (it != s->pending.end()) {
          it->second.value = *msg;
          it->second.done = true;
          s->cv.notify_all();
        }
      });
}
std::string MemoryPlugin::Name() const { return "memory"; }
std::string MemoryPlugin::Description() const {
  return "管理用户记忆和提醒：仅在用户明确要求时 save、forget 或 "
         "remind；list 查询记忆。remind 必须提供 delay_seconds。";
}
std::string MemoryPlugin::InputSchema() const {
  return R"schema({"type":"object","properties":{"action":{"type":"string","enum":["save","forget","list","remind"]},"content":{"type":"string","maxLength":1024},"delay_seconds":{"type":"integer","minimum":1,"maximum":2592000}},"required":["action"],"additionalProperties":false})schema";
}
std::string MemoryPlugin::Execute(const std::string &arguments,
                                  const CancellationToken &cancelled) {
  return Invoke(*impl_->state, arguments, cancelled);
}

} // namespace xiaocai_robot
CLASS_LOADER_REGISTER_CLASS(xiaocai_robot::MemoryPlugin,
                            xiaocai_robot::McpPlugin)
