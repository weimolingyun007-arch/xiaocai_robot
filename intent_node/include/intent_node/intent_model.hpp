#pragma once

#include "defination/intent_type.hpp"
#include "defination/memory_operation.hpp"
#include "defination/music_action.hpp"
#include "defination/volume_action.hpp"
#include "intent_node/intent_config.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <variant>

namespace xiaocai_robot {

class McpClientManager;

struct ChatIntent {};

struct LocalReply {
  std::string text;
  bool expect_reply = false;
};

struct DialogueIntent {
  common::IntentType type;
};

struct MusicIntent {
  common::MusicAction action;
  std::string query;
};

struct VolumeIntent {
  common::VolumeAction action;
  int percent = 0;
};

struct MemoryIntent {
  common::MemoryOperation operation;
  std::string content;
  int delay_seconds = 0;
};

using IntentPayload = std::variant<ChatIntent, DialogueIntent, MusicIntent,
                                   VolumeIntent, MemoryIntent, LocalReply>;

struct IntentResult {
  std::string normalized_text;
  IntentPayload payload{ChatIntent{}};
};

struct IntentPrediction {
  IntentResult result;
  std::string label;
  double confidence = 0.0;
  bool is_correction = false;
};

class IntentModel {
public:
  IntentModel(const IntentSettings &settings,
              const std::filesystem::path &config_path);
  ~IntentModel();

  IntentPrediction Infer(const std::string &text,
                         const std::string &previous_label,
                         const std::function<bool()> &cancelled);

private:
  std::string ClientCompletion(const std::string &prompt,
                               const std::string &text,
                               const std::string &grammar, int max_tokens,
                               const std::function<bool()> &cancelled) const;
  LocalReply ClientWeather(const std::string &text, bool is_follow_up,
                           const std::function<bool()> &cancelled);
  LocalReply ClientTime(const std::string &text);

  IntentSettings settings_;
  std::array<std::string, 3> prompts_;
  std::string route_grammar_;
  std::unique_ptr<McpClientManager> mcp_client_;
  int pending_weather_day_;
  std::chrono::steady_clock::time_point weather_deadline_;
};

} // namespace xiaocai_robot
