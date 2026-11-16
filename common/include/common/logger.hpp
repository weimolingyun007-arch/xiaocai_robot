#pragma once

#include "common/log_manager.hpp"

// The manager falls back to spdlog's default logger before initialization.
#define LOG_INFO(...)                                                          \
  ::xiaocai_robot::LogManager::GetInstance().Logger()->info(__VA_ARGS__)
#define LOG_WARN(...)                                                          \
  ::xiaocai_robot::LogManager::GetInstance().Logger()->warn(__VA_ARGS__)
#define LOG_ERROR(...)                                                         \
  ::xiaocai_robot::LogManager::GetInstance().Logger()->error(__VA_ARGS__)
