# intent_node 架构设计

## 1. 职责

`intent_node` 订阅语音识别文本，调用板端 LFM2.5‑350M 判断该直接回答、查询工具、操作设备还是转给 DeepSeek。模型用小蔡语料微调过，输出受约束的动作标签。常见事实解释问法转交 DeepSeek，问候等简短互动由本地生成。节点校验标签和参数，再调用对应的服务或发布 ROS 消息。

## 2. 总体架构

```mermaid
flowchart TD
    ASR[语音识别文本] --> Node[intent_node]
    Node --> Model[板端 LFM2.5]
    Model --> Route[路由和参数校验]
    Route --> Reply[简短互动和澄清]
    Route --> MCP[MCP 时间、天气和音乐状态]
    Route --> Control[音乐、音量、记忆和提醒]
    Route --> Cloud[复杂请求]
    MCP --> Reply
    Reply --> Speak[dialogue_node 管理本地播报]
    Cloud --> DS[dialogue_node 请求 DeepSeek]
```

| 输入示例 | 路径 |
| --- | --- |
| 你好，小蔡 | LFM2.5 生成简短中文回答，`dialogue_node` 管理播报 |
| 现在几点 | `intent_node` 调用本机 MCP 的 `execute_command`，命令为固定的 `date` 调用 |
| 深圳明天天气如何 | 从原话提取城市和日期，通过 `get_weather` 查询并播报 |
| 明天天气怎么样 | 追问城市，续听收到城市后沿用已请求的日期 |
| 现在音量是多少 | `intent_node` 直接请求 `audio_io_node` 提供的 `GetVolume` |
| 下一首 | 发布 `MusicCommand`，由 `music_node` 执行 |
| 帮我制定一个三天的旅游计划 | 由 `dialogue_node` 请求 DeepSeek |

## 3. 线程与会话

ROS 主线程接收语音文本、处理服务反馈和发布结果。推理线程等待最新请求，顺序完成模型和 MCP 调用。每次请求带一代编号，新请求、唤醒或停止播放语音可使旧推理结果失效。模型 HTTP 支持取消。本地回复和追问仍由对话节点管理语音、表情和续听状态。模型不可用时，复杂对话入口也接收回退请求。

## 4. ROS 2 接口

| 方向 | 接口 | 用途 |
| --- | --- | --- |
| 订阅 | `/xiaocai_robot/speech/text` | ASR 识别文本 |
| 订阅 | `/xiaocai_robot/speech/awake`、`/xiaocai_robot/audio/play` | 唤醒和取消事件 |
| 发布 | `/xiaocai_robot/dialogue/command` | 云端对话、本地回复、澄清和免打扰 |
| 发布 | `/xiaocai_robot/music/command`、`/xiaocai_robot/audio/volume_command`、`/xiaocai_robot/memory/command` | 音乐、音量调节、记忆和提醒动作 |
| 调用 | `/xiaocai_robot/audio/get_volume` | 查询实际音量 |
| 发布 | `/xiaocai_robot/tts/text` | 播报音量查询结果 |
| 提供 | `/xiaocai_robot/intent/feedback` | 写入待复核纠偏样本 |
| 发布 | `/xiaocai_robot/system/readiness` | 上报节点就绪 |

## 5. 配置与训练

`config/biz_config.toml` 的 `[local_model]` 定义推理 URL、模型别名、超时和 MCP URL。`config/route_prompt.txt` 与离线微调共享路由提示。纠偏样本保存在 `/userdata/config/intent_node/intent_feedback.sqlite3`，人工复核后可纳入下次训练。

模型下载、训练、量化权重和适配器打包见[板端意图模型训练](../training/README.md)。
