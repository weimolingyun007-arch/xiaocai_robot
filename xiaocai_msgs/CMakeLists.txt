cmake_minimum_required(VERSION 3.16)
project(xiaocai_msgs)

find_package(ament_cmake REQUIRED)
find_package(builtin_interfaces REQUIRED)
# Only the C/C++ and Python interfaces are used by this project. Some sysroots
# also register an optional Rust generator with incompatible templates.
set(CMAKE_DISABLE_FIND_PACKAGE_rosidl_generator_rs TRUE)
find_package(rosidl_default_generators REQUIRED)

rosidl_generate_interfaces(${PROJECT_NAME}
  "msg/AudioPlay.msg"
  "msg/AudioPlaybackResult.msg"
  "msg/AudioStream.msg"
  "msg/ConversationState.msg"
  "msg/DialogueCommand.msg"
  "msg/TtsRequest.msg"
  "msg/TtsResult.msg"
  "msg/MusicCommand.msg"
  "msg/MemoryCommand.msg"
  "msg/MemoryResult.msg"
  "msg/Reminder.msg"
  "msg/RobotState.msg"
  "msg/VolumeCommand.msg"
  "msg/MusicState.msg"
  "msg/MusicLyrics.msg"
  "msg/MusicLogin.msg"
  "msg/WifiStatus.msg"
  "msg/BleStatus.msg"
  "msg/BleScanResult.msg"
  "msg/BleScanList.msg"
  "msg/BleReceived.msg"
  "msg/NodeReadiness.msg"
  "srv/GetWifiList.srv"
  "srv/GetVolume.srv"
  "srv/SetVolume.srv"
  "srv/ConnectWifi.srv"
  "srv/GetWifiStatus.srv"
  "srv/ScanBle.srv"
  "srv/ConnectBle.srv"
  "srv/SendBleData.srv"
  "srv/SetBleNotification.srv"
  "srv/GetBleStatus.srv"
  "srv/SubmitIntentCorrection.srv"
  DEPENDENCIES builtin_interfaces
)

ament_export_dependencies(rosidl_default_runtime)
ament_package()
