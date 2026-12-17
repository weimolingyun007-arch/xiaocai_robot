# 小蔡板端意图模型训练

板端使用 LFM2.5‑350M QAD Q4_0，以及用小蔡语料训练的 LoRA 适配器。适配器学习业务路由、中文短答和天气城市提取。`data/intent_examples.jsonl`、`data/intent_correction_examples.jsonl` 和 `data/local_routes.jsonl` 提供分流训练数据，`data/local_answers.jsonl` 提供短答和城市提取样本。标签后面的 `!` 表示纠正上一轮操作。

## 准备训练模型

在开发机准备带 LFM2 支持的 Transformers（本次用 4.57.6）、PyTorch、tokenizers、PEFT、safetensors，以及能转换 LFM2 LoRA 的 llama.cpp 源码。开发机可使用 CPU 或 CUDA。

从 [Liquid AI 官方模型仓库](https://huggingface.co/LiquidAI/LFM2.5-350M) 下载训练权重及配置，再从[官方 GGUF 仓库](https://huggingface.co/LiquidAI/LFM2.5-350M-GGUF)将 `LFM2.5-350M-QAD-Q4_0.gguf` 下载到 `intent_node/assets/`。以下命令在工程根目录执行。

```bash
hf download LiquidAI/LFM2.5-350M --local-dir build/lfm2.5-350m
hf download LiquidAI/LFM2.5-350M-GGUF LFM2.5-350M-QAD-Q4_0.gguf \
  --local-dir intent_node/assets
python3 intent_node/training/train_local_model.py \
  --base build/lfm2.5-350m --output build/xiaocai-intent-adapter
python3 "$LLAMA_CPP_SOURCE/convert_lora_to_gguf.py" \
  --base build/lfm2.5-350m --outtype f16 \
  --outfile intent_node/assets/xiaocai-intent-lora.gguf build/xiaocai-intent-adapter/epoch-3
```

分流训练只读取标为 `train` 的样本，短答和城市提取使用专用训练集。三行提示均从 `config/route_prompt.txt` 读取。测试继续用独立 `test` 样本，并检查真实 ASR 转写、否定指令、追问缺参和工具错误。效果以板端实测为准。训练语料中的真实用户纠偏需要复核后再加入。

## 打包

将 AArch64 `llama-server` 或 `llama` 及对应动态库放在 `build/intent_runtime/bin`，也可以通过 `XIAOCAI_INTENT_RUNTIME_DIR` 指定目录。若独立构建 llama.cpp，使用支持 LFM2 的版本，目标为 `llama-server`，板端架构为 AArch64，启用 CPU 即可。此目录及 GGUF 文件保存在本地。`make ota` 将运行器、模型和适配器打入 OTA 包。启动脚本监听板端 `127.0.0.1:8083`。

## 公开数据筛选

`prepare_public_data.py` 读取 MASSIVE 的简体中文数据、XingChen 智能手机意图、Glaive 中文工具调用、SmallTalks 的中文日常对话和 CrossWOZ 训练数据，筛选与小蔡任务相关的样本。MASSIVE 的验证和测试划分保留在 `massive_evaluation.jsonl`。下载的数据和准备后的文件存放于 `build/intent_training/`。

```bash
python3 intent_node/training/prepare_public_data.py \
  --source build/intent_training/public_data --output build/intent_training/prepared
python3 intent_node/training/train_local_model.py \
  --base build/intent_training/base \
  --output build/intent_training/public-checkpoints \
  --public-data build/intent_training/prepared/public_train.jsonl
```

数据来源分别为 [MASSIVE](https://github.com/alexa/massive)、[XingChen](https://huggingface.co/datasets/XingChen-AGI/Xing4.0-29B-Intent-oss)、[Glaive 中文版](https://huggingface.co/datasets/llamafactory/glaive_toolcall_zh)、[SmallTalks](https://huggingface.co/datasets/SmallDoge/SmallTalks) 和 [CrossWOZ](https://github.com/thu-coai/CrossWOZ)。MASSIVE 使用 CC BY 4.0，其他来源标注 Apache 2.0。XingChen 和 SmallTalks 聚合的原始子集仍适用来源许可。处理脚本只选择 XingChen 自有智能手机子集和 SmallTalks 的中文日常对话子集。
