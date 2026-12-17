#pragma once

#include "common/logger.hpp"
#include "common/node_readiness_publisher.hpp"
#include "intent_node/intent_config.hpp"
#include "intent_node/intent_feedback_store.hpp"
#include "intent_node/intent_model.hpp"
#include "xiaocai_msgs/msg/audio_play.hpp"
#include "xiaocai_msgs/msg/dialogue_command.hpp"
#include "xiaocai_msgs/msg/memory_command.hpp"
#include "xiaocai_msgs/msg/music_command.hpp"
#include "xiaocai_msgs/msg/volume_command.hpp"
#include "xiaocai_msgs/srv/get_volume.hpp"
#include "xiaocai_msgs/srv/submit_intent_correction.hpp"
#include <rclcpp/rclcpp.hpp>
#include <std_msgs/msg/bool.hpp>
#include <std_msgs/msg/string.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace xiaocai_robot {

class IntentNode : public rclcpp::Node {
public:
  IntentNode();
  ~IntentNode() override;

private:
  // ROS communication initialization.
  void InitPublishers();
  void InitSubscribers();
  void InitClients();
  void InitServers();
  void InitTimers();

  // ROS message publishing.
  void PublishDialogueCommand(common::IntentType type, const std::string &text);

  // ROS client requests.
  void ClientVolume();

  // ROS subscription and service callbacks.
  void OnTextCallback(std_msgs::msg::String::SharedPtr message);
  void OnSubmitIntentCorrectionCallback(
      const std::shared_ptr<xiaocai_msgs::srv::SubmitIntentCorrection::Request>
          request,
      std::shared_ptr<xiaocai_msgs::srv::SubmitIntentCorrection::Response>
          response);

  // Local inference worker and result dispatch.
  void InferenceLoop();
  void DrainInference();
  void DispatchPrediction(IntentPrediction prediction);
  void CancelInference();

  IntentConfig intent_config_;
  common::NodeReadinessPublisher readiness_publisher_;
  IntentModel intent_model_;
  IntentFeedbackStore intent_feedback_store_;
  std::uint64_t next_memory_request_id_;
  bool feedback_store_ready_;
  std::string last_intent_text_;
  std::string last_predicted_label_;
  double last_predicted_score_;
  std::chrono::steady_clock::time_point last_intent_at_;
  rclcpp::Publisher<xiaocai_msgs::msg::DialogueCommand>::SharedPtr
      dialogue_command_publisher_;
  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr tts_text_publisher_;
  rclcpp::Publisher<xiaocai_msgs::msg::MusicCommand>::SharedPtr
      music_command_publisher_;
  rclcpp::Publisher<xiaocai_msgs::msg::VolumeCommand>::SharedPtr
      volume_command_publisher_;
  rclcpp::Publisher<xiaocai_msgs::msg::MemoryCommand>::SharedPtr
      memory_command_publisher_;
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr text_subscriber_;
  rclcpp::Subscription<std_msgs::msg::Bool>::SharedPtr speech_awake_subscriber_;
  rclcpp::Subscription<xiaocai_msgs::msg::AudioPlay>::SharedPtr
      audio_play_subscriber_;
  rclcpp::TimerBase::SharedPtr inference_timer_;
  rclcpp::Client<xiaocai_msgs::srv::GetVolume>::SharedPtr volume_get_client_;
  rclcpp::TimerBase::SharedPtr volume_query_timeout_timer_;
  bool volume_query_pending_{false};
  std::uint64_t volume_query_generation_{0};
  rclcpp::Service<xiaocai_msgs::srv::SubmitIntentCorrection>::SharedPtr
      intent_correction_server_;
  struct InferenceJob {
    std::string text;
    std::string previous_label;
    std::uint64_t generation;
  };
  std::atomic<bool> stopping_;
  std::atomic<std::uint64_t> generation_;
  std::mutex inference_mutex_;
  std::condition_variable inference_cv_;
  std::optional<InferenceJob> pending_job_;
  std::optional<IntentPrediction> completed_prediction_;
  std::thread inference_worker_;
};

} // namespace xiaocai_robot
