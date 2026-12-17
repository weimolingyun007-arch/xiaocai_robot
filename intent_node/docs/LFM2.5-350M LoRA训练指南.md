# LFM2.5-350M LoRA 训练指南

本文结合小蔡的训练脚本，介绍如何用 LoRA 微调 LFM2.5‑350M，以及训练产物如何在泰山板运行。当前模型与公开数据实验仍在验证，具体效果以实验日志为准。

## 1. 训练目标

小蔡通过语音识别得到文本。训练后的模型需要处理三类任务。

| 任务 | 用户输入 | 期望输出 | 后续处理 |
| --- | --- | --- | --- |
| 意图路由 | 下一首 | 下一首 | `intent_node` 发布音乐命令 |
| 简短回答 | 你好 | 你好呀，我是小蔡。 | 经对话节点播报 |
| 天气城市提取 | 深圳明天下雨吗 | 深圳 | 程序结合日期调用 MCP 天气工具 |
| 复杂问题路由 | 帮我设计三天旅行计划 | 转云端 | 转交 `dialogue_node` |

模型输出由程序解析。MCP 工具由程序发现和调用，查询结果来自实际工具接口。模型使用工具需要相应的接口、参数和执行代码。

## 2. LoRA 原理

模型中的线性层包含权重矩阵 `W`。LoRA 在选定的线性层添加两个较小的可训练矩阵 `A`、`B`。前向计算可写为：

```text
输出 = W × 输入 + (alpha / r) × B × A × 输入
```

这里 `r` 是低秩维度，`alpha` 控制更新的缩放比例。训练过程中原始权重 `W` 保持固定，优化器更新 LoRA 矩阵。训练后保存的适配器包含增量权重，推理时需要配合匹配的原始模型使用。

例如 `W` 的维度为 1024 × 1024，它有 1,048,576 个参数。当 `r = 16` 时，`A` 和 `B` 一共约有 32,768 个参数。实际参数量随被注入的层和维度变化。

## 3. 参与训练的文件

| 路径 | 作用 |
| --- | --- |
| `intent_node/config/route_prompt.txt` | 依次保存路由、短答、天气城市提取的提示词 |
| `intent_node/training/data/intent_examples.jsonl` | 项目意图样本，包含训练、验证和测试划分 |
| `intent_node/training/data/intent_correction_examples.jsonl` | 纠偏表达，供模型学习纠正前一轮指令 |
| `intent_node/training/data/local_routes.jsonl` | 补充时间、天气、音乐和云端路由样本 |
| `intent_node/training/data/local_answers.jsonl` | 简短问答和天气城市提取样本 |
| `intent_node/training/prepare_public_data.py` | 筛选并转换已下载的公开数据 |
| `intent_node/training/train_local_model.py` | 训练 LoRA 并保存每轮适配器 |

JSONL 文件每行是独立 JSON 对象。一个路由样本如下：

```json
{"text":"播放周杰伦的晴天","label":"music_play","split":"train"}
```

短答和城市提取样本包含任务名和期望输出：

```json
{"task":"weather_city","text":"广州明天下雨吗","target":"广州"}
```

分流样本只读取 `split` 为 `train` 的记录。项目的 `validation` 和 `test` 样本用于另外的评估。`local_answers.jsonl` 目前整体用于训练，因此短答和城市提取还需要另备未参与训练的测试题。

## 4. 一条样本怎样变成训练输入

假设提示词要求模型输出意图标签，用户说「下一首」。脚本将三部分拼成 LFM2.5 的对话格式：

```text
<|startoftext|><|im_start|>system
你是小蔡的意图路由器……<|im_end|>
<|im_start|>user
下一首<|im_end|>
<|im_start|>assistant
下一首<|im_end|>
```

Tokenizer 把文本切分成 token ID。脚本将提示词和用户输入位置的训练标签设为 `-100`，只对助手期望输出计算损失。这样模型根据前文预测「下一首」和结束标记。

输出与期望标签之间使用交叉熵损失。`loss.backward()` 计算梯度，`optimizer.step()` 更新 LoRA 参数，然后清空梯度进入下一批。日志中的 loss 描述当前批次拟合程度，模型能力需要在独立样本上验证。

## 5. 当前训练参数

训练参数在 `train_local_model.py` 中设置，部分可通过命令行调整。

| 参数 | 当前值 | 作用 |
| --- | --- | --- |
| 基础模型 | `LiquidAI/LFM2.5-350M` | 提供语言理解与生成能力 |
| 训练精度 | `bfloat16` | 保存和计算模型张量 |
| LoRA `r` | 16 | 控制增量矩阵的秩 |
| LoRA `alpha` | 32 | 控制 LoRA 更新的缩放 |
| 注入层 | `q_proj`、`k_proj`、`v_proj`、`out_proj`、`w1`、`w2`、`w3` | 选择参与 LoRA 微调的线性层 |
| 优化器 | AdamW | 根据梯度更新可训练参数 |
| 学习率 | `3e-4` | 控制每次参数更新的步幅 |
| 批次大小 | 8 | 一次梯度更新使用的样本数 |
| 默认训练轮数 | 3 | 完整遍历训练样本的次数 |
| 随机种子 | 42 | 固定 PyTorch 和样本批次随机数 |

本次公开数据实验显式设置 `--epochs 2 --threads 12`。脚本优先使用可用的 CUDA，否则使用 CPU。本次运行在开发电脑 CPU 上。

批次构造会将长度相近的样本分组以减少填充。当前脚本未提供命令行学习率、LoRA 秩和量化训练选项，调整这些参数需要修改训练代码。

## 6. 准备模型和环境

在工程根目录执行，以下目录对应当前实验。权重和训练环境存放在 `build/`，请保留足够磁盘空间。

```bash
python3 -m venv build/intent_training/venv
source build/intent_training/venv/bin/activate
pip install 'torch==2.9.1' 'transformers==4.57.6' 'peft==0.22.0' \
  tokenizers safetensors huggingface_hub pyarrow

hf download LiquidAI/LFM2.5-350M \
  --local-dir build/intent_training/base

hf download LiquidAI/LFM2.5-350M-GGUF \
  LFM2.5-350M-QAD-Q4_0.gguf \
  --local-dir intent_node/assets
```

训练读取原始 Hugging Face 模型权重和 tokenizer，板端推理使用官方 Q4 GGUF。CPU 环境应选择与本机兼容的 PyTorch 构建。工程本次使用 PyTorch 2.9.1 CPU 版本。

## 7. 准备训练数据

项目样本已在 `intent_node/training/data/`。公开数据需要先单独下载到 `build/intent_training/public_data/`，该目录的文件结构和筛选方式见 [训练目录说明](../training/README.md)。准备完成后运行：

```bash
python3 intent_node/training/prepare_public_data.py \
  --source build/intent_training/public_data \
  --output build/intent_training/prepared
```

脚本生成 `public_train.jsonl` 和 `massive_evaluation.jsonl`。前者与项目训练样本一起使用，后者保留 MASSIVE 原有的验证、测试划分。本次筛选得到 1,584 条公开训练样本，以及 829 条 MASSIVE 验证和测试样本。公开数据的字段和使用许可应按所选子集核对。

每类任务要覆盖常见口语、语音识别错误和边界表达。例如「播放两只老虎」「不要播放两只老虎」需要不同的期望结果。训练、验证和测试应避免重复句与近似模板跨集合出现。

## 8. 开始 LoRA 训练

```bash
python3 intent_node/training/train_local_model.py \
  --base build/intent_training/base \
  --output build/intent_training/public-checkpoints \
  --public-data build/intent_training/prepared/public_train.jsonl \
  --epochs 2 --batch-size 8 --threads 12
```

日志示例：

```text
epoch=1 step=10 loss=1.588
epoch=1 step=20 loss=1.053
```

每一轮结束后生成一个目录，例如 `public-checkpoints/epoch-1/`。其中 `adapter_model.safetensors` 保存适配器参数，`adapter_config.json` 记录 LoRA 配置。基础模型权重单独保存在 `base/`。

训练脚本当前不会自动在每轮结束后计算验证集指标，也不会自动挑选最佳轮次。需要对候选 checkpoint 分别执行相同的评估，再决定采用哪一轮。

## 9. 转换为 GGUF

使用支持 LFM2 的 llama.cpp 源码，将 PEFT 适配器转换为 llama.cpp 可加载的 GGUF：

```bash
export LLAMA_CPP_SOURCE="$PWD/build/llama.cpp-src"
PYTHONPATH="$LLAMA_CPP_SOURCE/gguf-py" \
python3 "$LLAMA_CPP_SOURCE/convert_lora_to_gguf.py" \
  --base build/intent_training/base \
  --outtype f16 \
  --outfile build/intent_training/public-checkpoints/epoch-1.gguf \
  build/intent_training/public-checkpoints/epoch-1
```

`--base` 提供模型配置和 tokenizer 信息。输出的 GGUF 是 LoRA 适配器，运行时还需 `LFM2.5-350M-QAD-Q4_0.gguf` 基础模型。基础模型采用量化版本，因此也需要对量化模型与适配器组合做实际测试。

## 10. 验证与板端运行

先在开发电脑用相同的独立测试集比较基础方案和候选适配器，分别统计意图类别、天气城市、短答、否定和缺参追问。不要只看总体准确率，还要查看音乐、音量等具体类别的误触发。

项目板端实验通过隔离 ROS 域运行候选节点，观察真实发布的话题消息和服务请求。测试包含「下一首」「音量调到百分之三十五」「不要播放两只老虎」以及天气追问。测试 MCP 可以返回预设结果，以便检查城市、日期参数，真实天气服务还需单独联调。

确认候选后，将适配器放到 `intent_node/assets/xiaocai-intent-lora.gguf`。板端启动脚本会调用 llama.cpp，主要参数如下：

```bash
llama server --host 127.0.0.1 --port 8083 \
  --model LFM2.5-350M-QAD-Q4_0.gguf \
  --lora xiaocai-intent-lora.gguf \
  --ctx-size 512 --threads 2 --parallel 1
```

实际模型路径和运行器路径由 `bringup/scripts/start_intent_model.sh` 组装。`intent_node` 通过本机 HTTP 请求推理服务，具体地址和超时放在 `intent_node/config/biz_config.toml`。

板端评估应同时记录单次请求耗时、模型进程峰值内存和服务状态，并在语音、音乐节点同时运行时复测。

## 11. 参考资料

- [Liquid AI 的 LFM2.5-350M 模型卡](https://huggingface.co/LiquidAI/LFM2.5-350M)
- [Hugging Face PEFT 的 LoRA 原理](https://huggingface.co/docs/peft/main/en/conceptual_guides/lora)
- [llama.cpp 的 LoRA 转换脚本](https://github.com/ggml-org/llama.cpp/blob/master/convert_lora_to_gguf.py)

## 12. 本次实验记录

项目场景加强版以公开样本第一轮适配器为起点，混合项目数据和按来源、任务、标签分组抽样的公开数据，使用 `--adapter`、`--public-per-group 20` 继续训练一轮。后续根据板端音量误判增加了回归样本，再以公开样本第二轮适配器为起点，使用 `--public-per-group 15 --learning-rate 0.0001` 训练一轮。增加的回归句属于训练样本，不能用来衡量独立泛化能力。

第二次加强后的候选在项目原有 72 条独立分流样本中判对 63 条。MASSIVE 测试集中按类别抽取 72 条，音乐播放 8/12、音乐状态 11/12、时间 11/12、音量降低 11/11、音量提高 11/12、天气 9/12、问候 1/1。这只是小样本测试，需继续核对 ASR 实际输入与更多表达。

泰山板隔离测试覆盖了时间、音量查询、音量设置、音乐切换、天气缺城市追问、相对提醒和复杂问题路由。真实 MCP 联调中，查时间约 1.9 秒，天气查询约 6.2 秒，含模型推理和网络查询。模型进程峰值约 473 MiB。云端行程问题返回语音文本约需 12.6 秒，网络和云端耗时会变化。

候选模型对「海水为什么是咸的」曾给出错误回答。当前实现将包含常见事实问法的本地短答路由到 DeepSeek，问候等短答仍由本地模型生成。正式板端实测中，海水和蓝天问题通过 DeepSeek 返回，时间和天气通过 MCP 返回。该处理覆盖常见问法，事实问题仍可能使用其他表达，需持续扩充测试。
