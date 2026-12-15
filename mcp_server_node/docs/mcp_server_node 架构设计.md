# mcp_server_node 架构设计

## 职责

节点通过只监听本机的 Streamable HTTP 提供 MCP 工具，并将工具请求转为 ROS 请求。SDK 在后台处理 MCP 请求，ROS 执行器处理服务与话题回调；工具不能在 ROS 执行器中同步等待由同一执行器处理的回调。

内置动态插件包括 `audio_control`（查询与设置音量）、`music_control`（查询与控制音乐）、`get_weather`（查询天气）、`execute_command`（执行配置允许的系统命令）和 `memory`（管理记忆与提醒）。天气实现和配置位于本节点。对话节点的后台记忆预取和安静模式管理仍直接使用 ROS 接口。

## 插件

插件基类定义在 `include/mcp_server_node/mcp_plugin.hpp`。子类名以 `Plugin` 结尾，头文件和实现文件分别以 `_plugin.hpp` 和 `_plugin.cpp` 结尾。头文件位于 `include/mcp_server_node/plugins/`，实现位于 `src/plugins/`。每个插件继承 `McpPlugin`，实现初始化、工具名称、描述、参数格式和执行入口，并通过 `CLASS_LOADER_REGISTER_CLASS` 注册。Server 使用 ROS 2 的 `class_loader` 按动态库路径加载类，同一动态库可注册多个工具。

Server 仅接受当前基类类型及版本；后续不兼容的接口必须使用新的基类类型。插件实例由加载它的 `ClassLoader` 管理，Server 保持加载器存活直到实例销毁。插件和 Server 需要使用兼容的 C++ ABI、编译器及 ROS 环境。天气查询逻辑位于 `WeatherPlugin` 类中，类声明位于 `include/mcp_server_node/plugins/`，实现位于 `src/plugins/weather_plugin.cpp`。

节点启动时及运行中每 5 秒扫描插件目录并注册新的 `.so`，工具名重复或加载失败时记录日志，不影响其他插件。构建完成的插件应先复制为临时文件，再原子重命名为 `.so`，避免扫描到未复制完成的文件。新增插件无需重新编译或重启 Server；已加载插件不支持热替换或卸载，替换和删除需重启节点。插件代码拥有与节点进程相同的权限，只能加载可信插件。

`config/biz_config.toml` 中 `[server].plugin_directory` 设置插件目录。默认目录 `/home/lckfb/xiaocai_robot/plugins/mcp_server_node`；OTA 更新时保留用户额外安装的 `.so`，同名内置插件由安装包更新。

## 音频与音乐工具

- `audio_control` 的 `action` 为 `get`、`up`、`down` 或 `set`。`set` 需要 `percent`，范围 0～150。查询调用 `audio_io_node` 的 `/xiaocai_robot/audio/get_volume`，调节调用 `/xiaocai_robot/audio/set_volume`；设置超时后不自动重试。
- `music_control` 的 `action` 为 `status`、`play`、`pause`、`resume`、`stop`、`next` 或 `previous`；`play` 需要歌曲查询词 `query`。状态查询使用最近接收到的音乐状态，控制通过带请求编号的 ROS 话题关联结果。

音量设置服务回复成功表示音频节点报告硬件及软件增益均已设置；发生错误时硬件可能已经部分更新。语音识别路径中的音量查询仍使用原有的 `GetVolume` 服务。

## 对话接入

`dialogue_node` 中的 `mcp_enabled`、`mcp_url` 控制本机连接。工具列表在模型请求前获取；`audio_control`、`music_control`、`get_weather` 和 `execute_command` 使用原名，其余小蔡插件以 `xiaocai_` 前缀呈现。发现失败时使用原有的本地音量查询路径。HTTP 连接和工具调用失败返回错误，不自动重试。

额外的 `[mcp.servers.<名称>]` 可配置外部 Streamable HTTP Server；`tools` 是明确允许暴露给模型的工具名称列表，呈现名称带 `mcp_<名称>_` 前缀。当前仅转发结构化结果或单条文本结果。Server 的 API Key、鉴权、协议兼容性及板端运行效果仍需验证。

## 待完成

- 完善工具调用取消和超时后的未知状态处理，防止重复操作。
- 完善外部服务认证、更多工具内容类型以及重连与取消。
- 验证 SDK 与外部服务兼容性、资源占用、插件更新和板端启动关闭行为。

## 系统命令执行

`execute_command` 接受命令名 `command` 和可选的字符串数组 `args`。模型从工具描述中看到配置允许的命令和参数规则。Server 从 `[command_execution.<命令名>]` 读取程序绝对路径、最大参数数量和参数正则白名单，每个参数必须完整匹配其中一条规则。程序直接以 `posix_spawn` 启动，不调用 Shell，也不支持管道、重定向或命令拼接。子进程只继承精简环境，不传递节点凭据。

```toml
[command_execution.date]
description = "查询当前系统日期和时间；格式使用 date 的 + 格式参数，可用 -u 查询 UTC"
executable = "/usr/bin/date"
max_args = 2
allowed_arg_patterns = ['^-u$', '^\+[A-Za-z0-9%:._/ -]{1,120}$']
```

调用示例：`execute_command({"command":"date","args":["+%Y-%m-%d %H:%M:%S"]})`。执行正常退出时返回 `ok`、`stdout`、`stderr` 和 `exit_code`；命令不被允许、参数校验失败、超时等返回错误。单次限时 3 秒，输出合计上限 16 KiB。时间和时区来自系统。新增命令或修改参数规则需要重启节点。

命令和正则规则由配置维护者审查；白名单不会自动判断程序和参数是否只读。模型提供的每个参数可以自由组合，配置时也必须确认所有允许的组合都安全。
