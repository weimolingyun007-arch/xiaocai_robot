#include "mcp_server_node/plugins/command_execution_plugin.hpp"
#include "common/node_config_base.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <class_loader/register_macro.hpp>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <regex>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
namespace {
using Json = nlohmann::json;
struct Command {
  std::string executable;
  std::string description;
  std::vector<std::string> patterns;
  std::vector<std::regex> allowed;
  std::size_t max_args{0};
};
class CommandConfig : public xiaocai_robot::NodeConfigBase {
public:
  CommandConfig() : NodeConfigBase("mcp_server_node") {
    const auto *table = Document()["command_execution"].as_table();
    if (!table)
      return;
    for (const auto &[key, entry] : *table) {
      const auto *row = entry.as_table();
      if (!row)
        continue;
      auto executable = (*row)["executable"].value<std::string>();
      auto description = (*row)["description"].value<std::string>();
      auto maximum = (*row)["max_args"].value<std::int64_t>();
      const auto *patterns = (*row)["allowed_arg_patterns"].as_array();
      if (!executable || executable->empty() || executable->front() != '/' ||
          !description || !maximum || *maximum < 0 || *maximum > 32 ||
          !patterns)
        continue;
      try {
        Command cmd{*executable,
                    *description,
                    {},
                    {},
                    static_cast<std::size_t>(*maximum)};
        for (const auto &item : *patterns) {
          auto value = item.value<std::string>();
          if (!value || value->size() > 512 || value->empty())
            throw std::runtime_error("invalid pattern");
          cmd.patterns.push_back(*value);
          cmd.allowed.emplace_back(*value, std::regex::ECMAScript |
                                               std::regex::optimize);
        }
        commands.emplace(std::string(key.str()), std::move(cmd));
      } catch (const std::exception &) {
        continue;
      }
    }
  }
  std::map<std::string, Command> commands;
};
struct State {
  CommandConfig config;
  std::string schema, description;
};
std::string Result(const Json &value) { return value.dump(); }
Json Run(const Command &command, const std::vector<std::string> &arguments,
         const xiaocai_robot::CancellationToken &cancelled) {
  int out[2], err[2];
  if (pipe2(out, O_CLOEXEC) != 0)
    return {{"ok", false}, {"error", "cannot create stdout pipe"}};
  if (pipe2(err, O_CLOEXEC) != 0) {
    close(out[0]);
    close(out[1]);
    return {{"ok", false}, {"error", "cannot create stderr pipe"}};
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, err[1], STDERR_FILENO);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null",
                                   O_RDONLY, 0);
  for (int fd : {out[0], out[1], err[0], err[1]})
    posix_spawn_file_actions_addclose(&actions, fd);
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
  posix_spawnattr_setpgroup(&attr, 0);
  std::vector<std::string> strings{command.executable};
  strings.insert(strings.end(), arguments.begin(), arguments.end());
  std::vector<char *> argv;
  for (auto &s : strings)
    argv.push_back(s.data());
  argv.push_back(nullptr);
  // Do not expose the node's credentials and environment to model-selected
  // programs.
  std::vector<std::string> vars{"PATH=/usr/bin:/bin", "LANG=C.UTF-8"};
  if (const char *tz = std::getenv("TZ"))
    vars.emplace_back(std::string("TZ=") + tz);
  std::vector<char *> env;
  for (auto &s : vars)
    env.push_back(s.data());
  env.push_back(nullptr);
  pid_t pid = -1;
  int error = posix_spawn(&pid, command.executable.c_str(), &actions, &attr,
                          argv.data(), env.data());
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attr);
  close(out[1]);
  close(err[1]);
  if (error) {
    close(out[0]);
    close(err[0]);
    return {{"ok", false}, {"error", "cannot start configured command"}};
  }
  for (int fd : {out[0], err[0]}) {
    int flags = fcntl(fd, F_GETFL);
    if (flags >= 0)
      fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  std::string output, errors;
  bool ended = false, timed_out = false, too_large = false;
  int status = 0;
  auto drain = [&](int fd, std::string &dest) {
    char buffer[4096];
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0) {
      if (output.size() + errors.size() + static_cast<std::size_t>(n) > 16384) {
        too_large = true;
        return;
      }
      dest.append(buffer, static_cast<std::size_t>(n));
    }
  };
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!ended) {
    drain(out[0], output);
    drain(err[0], errors);
    if (too_large)
      break;
    auto res = waitpid(pid, &status, WNOHANG);
    if (res == pid) {
      ended = true;
      break;
    }
    if (res < 0 && errno != EINTR)
      break;
    if ((cancelled && cancelled()) ||
        std::chrono::steady_clock::now() >= deadline) {
      timed_out = true;
      break;
    }
    pollfd fds[] = {{out[0], POLLIN, 0}, {err[0], POLLIN, 0}};
    poll(fds, 2, 50);
  }
  if (!ended) {
    kill(-pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
  }
  drain(out[0], output);
  drain(err[0], errors);
  close(out[0]);
  close(err[0]);
  if (too_large)
    return {{"ok", false}, {"error", "command output exceeded limit"}};
  if (timed_out)
    return {{"ok", false}, {"error", "command cancelled or timed out"}};
  if (!ended || !WIFEXITED(status))
    return {{"ok", false},
            {"error", "command process terminated unexpectedly"}};
  const int code = WEXITSTATUS(status);
  return {{"ok", code == 0},
          {"stdout", output},
          {"stderr", errors},
          {"exit_code", code}};
}
std::string Invoke(State &context, const std::string &arguments,
                   const xiaocai_robot::CancellationToken &cancelled) {
  try {
    auto args = Json::parse(arguments);
    if (!args.is_object() || !args.contains("command") ||
        !args["command"].is_string() ||
        (args.contains("args") && !args["args"].is_array()))
      return Result({{"ok", false}, {"error", "invalid arguments"}});
    for (auto it = args.begin(); it != args.end(); ++it)
      if (it.key() != "command" && it.key() != "args")
        return Result({{"ok", false}, {"error", "unexpected argument"}});
    auto &commands = context.config.commands;
    auto it = commands.find(args["command"].get<std::string>());
    if (it == commands.end())
      return Result({{"ok", false}, {"error", "command not allowed"}});
    std::vector<std::string> values;
    if (args.contains("args"))
      for (const auto &item : args["args"]) {
        if (!item.is_string())
          return Result({{"ok", false}, {"error", "invalid command argument"}});
        auto value = item.get<std::string>();
        if (value.size() > 256 || value.find('\0') != std::string::npos ||
            !std::any_of(it->second.allowed.begin(), it->second.allowed.end(),
                         [&](const auto &pattern) {
                           return std::regex_match(value, pattern);
                         }))
          return Result(
              {{"ok", false}, {"error", "command argument not allowed"}});
        values.push_back(std::move(value));
      }
    if (values.size() > it->second.max_args)
      return Result({{"ok", false}, {"error", "too many command arguments"}});
    return Result(Run(it->second, values, cancelled));
  } catch (...) {
    return Result({{"ok", false}, {"error", "command execution failed"}});
  }
}
} // namespace
namespace xiaocai_robot {
struct CommandExecutionPlugin::Impl {
  std::unique_ptr<State> state;
};
CommandExecutionPlugin::CommandExecutionPlugin()
    : impl_(std::make_unique<Impl>()) {}
CommandExecutionPlugin::~CommandExecutionPlugin() = default;
void CommandExecutionPlugin::Initialize(rclcpp::Node &) {
  impl_->state = std::make_unique<State>();
  auto *s = impl_->state.get();
  if (s->config.commands.empty())
    throw std::runtime_error("no commands configured");
  Json names = Json::array();
  s->description = "执行板端允许的只读系统命令，command 是命令名，args "
                   "是参数数组。允许的命令和参数：";
  for (const auto &[name, command] : s->config.commands) {
    names.push_back(name);
    s->description += name + "（" + command.description + "；最多" +
                      std::to_string(command.max_args) + "个参数；参数须匹配：";
    for (const auto &pattern : command.patterns)
      s->description += pattern + " ";
    s->description += "）；";
  }
  s->schema = Json{
      {"type", "object"},
      {"properties",
       {{"command", {{"type", "string"}, {"enum", names}}},
        {"args",
         {{"type", "array"},
          {"items", {{"type", "string"}, {"maxLength", 256}}},
          {"maxItems", 32}}}}},
      {"required", Json::array({"command"})},
      {"additionalProperties",
       false}}.dump();
}
std::string CommandExecutionPlugin::Name() const { return "execute_command"; }
std::string CommandExecutionPlugin::Description() const {
  return impl_->state->description;
}
std::string CommandExecutionPlugin::InputSchema() const {
  return impl_->state->schema;
}
std::string
CommandExecutionPlugin::Execute(const std::string &arguments,
                                const CancellationToken &cancelled) {
  return Invoke(*impl_->state, arguments, cancelled);
}

} // namespace xiaocai_robot
CLASS_LOADER_REGISTER_CLASS(xiaocai_robot::CommandExecutionPlugin,
                            xiaocai_robot::McpPlugin)
