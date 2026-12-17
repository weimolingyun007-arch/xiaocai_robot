#include "intent_node/intent_node.hpp"
#include "defination/intent_type.hpp"
#include "defination/memory_operation.hpp"
#include "defination/music_action.hpp"
#include "defination/volume_action.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace xiaocai_robot {

namespace {

constexpr auto kCorrectionContextTimeout = std::chrono::seconds(60);

const char *IntentResultName(const IntentResult &result) {
  return std::visit(
      [](const auto &intent) -> const char * {
        using T = std::decay_t<decltype(intent)>;
        if constexpr (std::is_same_v<T, ChatIntent>) {
          return common::IntentName(common::IntentType::Chat);
        } else if constexpr (std::is_same_v<T, LocalReply>) {
          return "local_reply";
        } else if constexpr (std::is_same_v<T, DialogueIntent>) {
          return common::IntentName(intent.type);
        } else if constexpr (std::is_same_v<T, MusicIntent>) {
          return common::MusicActionName(intent.action);
        } else if constexpr (std::is_same_v<T, VolumeIntent>) {
          switch (intent.action) {
          case common::VolumeAction::Up:
            return "volume_up";
          case common::VolumeAction::Down:
            return "volume_down";
          case common::VolumeAction::Set:
            return "volume_set";
          }
          return "unknown_volume_action";
        } else {
          switch (intent.operation) {
          case common::MemoryOperation::SaveFact:
            return "memory_save";
          case common::MemoryOperation::ForgetFact:
            return "memory_forget";
          case common::MemoryOperation::ListFacts:
            return "memory_list";
          case common::MemoryOperation::AddReminder:
            return "reminder_create";
          case common::MemoryOperation::SetQuiet:
          case common::MemoryOperation::GetQuiet:
            return "unknown_memory_operation";
          }
          return "unknown_memory_operation";
        }
      },
      result.payload);
}

} // namespace

IntentNode::IntentNode()
    : Node("intent_node"), intent_config_(),
      readiness_publisher_(*this, "intent_node"),
      intent_model_(intent_config_.Settings(), intent_config_.ConfigPath()),
      intent_feedback_store_(intent_config_.Settings().feedback_database_path),
      next_memory_request_id_(0), feedback_store_ready_(false),
      last_intent_text_(), last_predicted_label_(), last_predicted_score_(0.0),
      last_intent_at_(), stopping_(false), generation_(0) {
  LogManager::GetInstance().Initialize("intent_node", intent_config_.Logging());
  if (intent_config_.Settings().feedback_collection_enabled) {
    std::string error;
    feedback_store_ready_ = intent_feedback_store_.Initialize(error);
    if (feedback_store_ready_)
      LOG_INFO("Intent feedback database initialized at {}",
               intent_config_.Settings().feedback_database_path);
    else
      LOG_ERROR("Unable to initialize intent feedback database: {}", error);
  }

  InitPublishers();
  InitSubscribers();
  InitClients();
  InitServers();
  InitTimers();
  inference_worker_ = std::thread([this] { InferenceLoop(); });
  readiness_publisher_.MarkReady();
}

IntentNode::~IntentNode() {
  {
    std::lock_guard<std::mutex> lock(inference_mutex_);
    stopping_.store(true);
  }
  inference_cv_.notify_all();
  if (inference_worker_.joinable())
    inference_worker_.join();
}

void IntentNode::InitPublishers() {
  int initialized_count = 0;
  dialogue_command_publisher_ =
      create_publisher<xiaocai_msgs::msg::DialogueCommand>(
          "/xiaocai_robot/dialogue/command", 10);
  ++initialized_count;
  tts_text_publisher_ =
      create_publisher<std_msgs::msg::String>("/xiaocai_robot/tts/text", 10);
  ++initialized_count;
  music_command_publisher_ = create_publisher<xiaocai_msgs::msg::MusicCommand>(
      "/xiaocai_robot/music/command", 10);
  ++initialized_count;
  volume_command_publisher_ =
      create_publisher<xiaocai_msgs::msg::VolumeCommand>(
          "/xiaocai_robot/audio/volume_command", 10);
  ++initialized_count;
  memory_command_publisher_ =
      create_publisher<xiaocai_msgs::msg::MemoryCommand>(
          "/xiaocai_robot/memory/command", 10);
  ++initialized_count;
  LOG_INFO("Initialized {} publishers", initialized_count);
}

void IntentNode::InitSubscribers() {
  int initialized_count = 0;
  text_subscriber_ = create_subscription<std_msgs::msg::String>(
      "/xiaocai_robot/speech/text", 10,
      [this](std_msgs::msg::String::SharedPtr message) {
        OnTextCallback(message);
      });
  ++initialized_count;
  speech_awake_subscriber_ = create_subscription<std_msgs::msg::Bool>(
      "/xiaocai_robot/speech/awake", 10,
      [this](std_msgs::msg::Bool::SharedPtr message) {
        if (message->data)
          CancelInference();
      });
  ++initialized_count;
  audio_play_subscriber_ = create_subscription<xiaocai_msgs::msg::AudioPlay>(
      "/xiaocai_robot/audio/play", 10,
      [this](xiaocai_msgs::msg::AudioPlay::SharedPtr message) {
        if (message->path.empty())
          CancelInference();
      });
  ++initialized_count;
  LOG_INFO("Initialized {} subscribers", initialized_count);
}

void IntentNode::InitClients() {
  volume_get_client_ = create_client<xiaocai_msgs::srv::GetVolume>(
      "/xiaocai_robot/audio/get_volume");
}

void IntentNode::InitServers() {
  intent_correction_server_ = create_service<
      xiaocai_msgs::srv::SubmitIntentCorrection>(
      "/xiaocai_robot/intent/feedback",
      [this](
          std::shared_ptr<xiaocai_msgs::srv::SubmitIntentCorrection::Request>
              request,
          std::shared_ptr<xiaocai_msgs::srv::SubmitIntentCorrection::Response>
              response) {
        OnSubmitIntentCorrectionCallback(request, response);
      });
}

void IntentNode::InitTimers() {
  inference_timer_ = create_wall_timer(std::chrono::milliseconds(20),
                                       [this] { DrainInference(); });
}

void IntentNode::PublishDialogueCommand(common::IntentType type,
                                        const std::string &text) {
  xiaocai_msgs::msg::DialogueCommand message;
  message.timestamp = now();
  message.type = static_cast<std::uint8_t>(type);
  message.text = text;
  dialogue_command_publisher_->publish(message);
}

void IntentNode::ClientVolume() {
  if (!volume_get_client_->service_is_ready()) {
    std_msgs::msg::String response;
    response.data = "音量查询暂时不可用。";
    tts_text_publisher_->publish(response);
    return;
  }
  if (volume_query_pending_)
    volume_get_client_->prune_pending_requests();
  if (volume_query_timeout_timer_)
    volume_query_timeout_timer_->cancel();
  const auto generation = ++volume_query_generation_;
  volume_query_pending_ = true;
  volume_query_timeout_timer_ =
      create_wall_timer(std::chrono::seconds(2), [this, generation] {
        if (!volume_query_pending_ || generation != volume_query_generation_)
          return;
        volume_query_pending_ = false;
        volume_get_client_->prune_pending_requests();
        std_msgs::msg::String response;
        response.data = "音量查询暂时不可用。";
        tts_text_publisher_->publish(response);
        volume_query_timeout_timer_->cancel();
      });

  auto request = std::make_shared<xiaocai_msgs::srv::GetVolume::Request>();
  request->timestamp = now();
  volume_get_client_->async_send_request(
      request,
      [this, generation](
          rclcpp::Client<xiaocai_msgs::srv::GetVolume>::SharedFuture future) {
        if (!volume_query_pending_ || generation != volume_query_generation_)
          return;
        volume_query_pending_ = false;
        if (volume_query_timeout_timer_)
          volume_query_timeout_timer_->cancel();
        std_msgs::msg::String response;
        try {
          const auto result = future.get();
          response.data =
              result->percent >= 0 && result->percent <= 150
                  ? "当前音量是百分之" + std::to_string(result->percent) + "。"
                  : "音量查询暂时不可用。";
        } catch (const std::exception &) {
          response.data = "音量查询暂时不可用。";
        }
        tts_text_publisher_->publish(response);
      });
}

void IntentNode::OnTextCallback(std_msgs::msg::String::SharedPtr message) {
  if (message->data.find_first_not_of(" \t\r\n") == std::string::npos)
    return;
  CancelInference();
  const bool has_recent_intent =
      std::chrono::steady_clock::now() - last_intent_at_ <=
      kCorrectionContextTimeout;
  {
    std::lock_guard<std::mutex> lock(inference_mutex_);
    pending_job_ = InferenceJob{std::move(message->data),
                                has_recent_intent ? last_predicted_label_ : "",
                                generation_.load()};
  }
  inference_cv_.notify_one();
}

void IntentNode::InferenceLoop() {
  while (!stopping_.load()) {
    InferenceJob job;
    {
      std::unique_lock<std::mutex> lock(inference_mutex_);
      inference_cv_.wait(lock,
                         [this] { return stopping_.load() || pending_job_; });
      if (stopping_.load())
        return;
      job = std::move(*pending_job_);
      pending_job_.reset();
    }
    auto prediction =
        intent_model_.Infer(job.text, job.previous_label, [this, &job] {
          return stopping_.load() || generation_.load() != job.generation;
        });
    std::lock_guard<std::mutex> lock(inference_mutex_);
    if (generation_.load() == job.generation)
      completed_prediction_ = std::move(prediction);
  }
}

void IntentNode::DrainInference() {
  std::optional<IntentPrediction> prediction;
  {
    std::lock_guard<std::mutex> lock(inference_mutex_);
    prediction.swap(completed_prediction_);
  }
  if (prediction)
    DispatchPrediction(std::move(*prediction));
}

void IntentNode::CancelInference() {
  std::lock_guard<std::mutex> lock(inference_mutex_);
  ++generation_;
  pending_job_.reset();
  completed_prediction_.reset();
  if (volume_query_pending_) {
    volume_query_pending_ = false;
    volume_query_timeout_timer_->cancel();
    volume_get_client_->prune_pending_requests();
  }
}

void IntentNode::DispatchPrediction(IntentPrediction prediction) {
  IntentResult result = std::move(prediction.result);
  if (result.normalized_text.empty())
    return;

  if (prediction.is_correction) {
    const std::string corrected_label = prediction.label;
    const bool has_recent_intent =
        !last_intent_text_.empty() &&
        std::chrono::steady_clock::now() - last_intent_at_ <=
            kCorrectionContextTimeout;
    if (has_recent_intent && !last_predicted_label_.empty() &&
        last_predicted_label_ != corrected_label && feedback_store_ready_) {
      std::string error;
      std::int64_t sample_id = 0;
      if (intent_feedback_store_.SaveCorrection(
              now().nanoseconds(), last_intent_text_, result.normalized_text,
              last_predicted_label_, corrected_label, last_predicted_score_,
              sample_id, error)) {
        LOG_INFO("Saved correction for '{}' as pending sample {}",
                 last_intent_text_, sample_id);
      } else {
        LOG_WARN("Unable to save intent correction: {}", error);
      }
    }

    LOG_INFO("Model identified a user intent correction: {} -> {}",
             last_predicted_label_, corrected_label);
  }

  last_intent_text_ = result.normalized_text;
  last_predicted_label_ = prediction.label;
  last_predicted_score_ = prediction.confidence;
  last_intent_at_ = std::chrono::steady_clock::now();

  std::visit(
      [this, &result](const auto &intent) {
        using T = std::decay_t<decltype(intent)>;
        if constexpr (std::is_same_v<T, ChatIntent>) {
          PublishDialogueCommand(common::IntentType::Chat,
                                 result.normalized_text);
        } else if constexpr (std::is_same_v<T, LocalReply>) {
          PublishDialogueCommand(intent.expect_reply
                                     ? common::IntentType::LocalQuestion
                                     : common::IntentType::LocalReply,
                                 intent.text);
        } else if constexpr (std::is_same_v<T, DialogueIntent>) {
          if (intent.type == common::IntentType::VolumeGet) {
            ClientVolume();
            return;
          }
          PublishDialogueCommand(intent.type, result.normalized_text);
        } else if constexpr (std::is_same_v<T, MusicIntent>) {
          xiaocai_msgs::msg::MusicCommand message;
          message.timestamp = now();
          message.action = static_cast<std::uint8_t>(intent.action);
          message.query = intent.query;
          music_command_publisher_->publish(message);
        } else if constexpr (std::is_same_v<T, VolumeIntent>) {
          xiaocai_msgs::msg::VolumeCommand message;
          message.timestamp = now();
          message.action = static_cast<std::uint8_t>(intent.action);
          message.percent = intent.percent;
          volume_command_publisher_->publish(message);
        } else if constexpr (std::is_same_v<T, MemoryIntent>) {
          xiaocai_msgs::msg::MemoryCommand message;
          message.timestamp = now();
          message.operation = static_cast<std::uint8_t>(intent.operation);
          message.request_id =
              "intent-" + std::to_string(++next_memory_request_id_);
          message.content = intent.content;
          message.delay_seconds = intent.delay_seconds;
          memory_command_publisher_->publish(message);
        }
      },
      result.payload);

  LOG_INFO("{}: {}", IntentResultName(result), result.normalized_text);
}

void IntentNode::OnSubmitIntentCorrectionCallback(
    const std::shared_ptr<xiaocai_msgs::srv::SubmitIntentCorrection::Request>
        request,
    std::shared_ptr<xiaocai_msgs::srv::SubmitIntentCorrection::Response>
        response) {
  if (!intent_config_.Settings().feedback_collection_enabled) {
    response->error = "intent feedback collection is disabled";
    return;
  }
  if (!feedback_store_ready_) {
    response->error = "intent feedback database is unavailable";
    return;
  }
  if (request->timestamp.sec < 0 || request->timestamp.nanosec >= 1000000000U) {
    response->error = "timestamp is invalid";
    return;
  }

  const std::int64_t timestamp_ns =
      static_cast<std::int64_t>(request->timestamp.sec) * 1000000000LL +
      request->timestamp.nanosec;
  std::string error;
  response->accepted = intent_feedback_store_.SaveCorrection(
      timestamp_ns, request->text, request->correction_text,
      request->predicted_label, request->corrected_label,
      request->predicted_score, response->sample_id, error);
  if (!response->accepted) {
    response->error = std::move(error);
    LOG_WARN("Rejected intent correction sample: {}", response->error);
    return;
  }

  LOG_INFO("Saved pending intent correction sample {}", response->sample_id);
}

} // namespace xiaocai_robot
