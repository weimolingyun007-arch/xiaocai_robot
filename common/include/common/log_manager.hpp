#pragma once

#include <spdlog/logger.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace xiaocai_robot {

struct LogManagerConfig {
  std::filesystem::path directory;
  std::string level{"info"};
  std::string pattern{"%Y-%m-%d %H:%M:%S.%e [%^%l%$] [%n] %v"};
  std::size_t max_file_size_bytes{20U * 1024U * 1024U};
  std::size_t max_files_per_day{3U};
  int retention_days{7};
  bool console{true};
};

// One manager per process. Initialize it once after reading node configuration.
class LogManager {
public:
  static LogManager &GetInstance();
  void Initialize(std::string logger_name, LogManagerConfig config);
  std::shared_ptr<spdlog::logger> Logger() const;

  LogManager(const LogManager &) = delete;
  LogManager &operator=(const LogManager &) = delete;

private:
  LogManager() = default;
  std::once_flag init_once_;
  std::shared_ptr<spdlog::logger> logger_;
};

} // namespace xiaocai_robot
