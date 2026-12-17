#!/usr/bin/env python3
"""Fine-tune LFM2.5-350M for routing, short replies, and weather city extraction."""
import argparse
import json
import random
from pathlib import Path

import torch
from peft import LoraConfig, PeftModel, get_peft_model
from tokenizers import Tokenizer
from transformers import AutoModelForCausalLM


LABELS = {
    'chat': '回答', 'cloud': '转云端', 'time': '查时间', 'weather': '查天气',
    'music_status': '查音乐', 'music_play': '播放音乐', 'music_pause': '暂停音乐',
    'music_resume': '恢复音乐', 'music_stop': '停止音乐', 'music_next': '下一首',
    'music_previous': '上一首', 'volume_get': '查音量', 'volume_set': '设音量',
    'volume_up': '调大音量', 'volume_down': '调小音量', 'quiet_off': '关闭免打扰',
    'quiet_on': '开启免打扰', 'memory_list': '查询记忆', 'memory_forget': '删除记忆',
    'memory_save': '保存记忆', 'reminder_create': '创建提醒',
    'reminder_clarify': '补充提醒',
}
ROOT = Path(__file__).resolve().parent


def load_rows():
    rows = {}
    for file in ('intent_examples.jsonl', 'intent_correction_examples.jsonl', 'local_routes.jsonl'):
        with (ROOT / 'data' / file).open() as stream:
            for line in stream:
                row = json.loads(line)
                if row['split'] != 'train':
                    continue
                label = LABELS[row['label']] + ('!' if row.get('is_correction') else '')
                rows[row['text']] = label
    return sorted(rows.items())


def format_example(prompt, text, target):
    prefix = (f'<|startoftext|><|im_start|>system\n{prompt}<|im_end|>\n'
              f'<|im_start|>user\n{text}<|im_end|>\n<|im_start|>assistant\n')
    return prefix, target + '<|im_end|>'


def batches(dataset, batch_size, pad, rng):
    # Group comparable lengths together to limit padding on CPU.
    dataset = sorted(dataset, key=lambda row: len(row[0]) + rng.randrange(24))
    groups = [dataset[i:i + batch_size] for i in range(0, len(dataset), batch_size)]
    rng.shuffle(groups)
    for group in groups:
        width = max(len(ids) for ids, _ in group)
        inputs = [ids + [pad] * (width - len(ids)) for ids, _ in group]
        labels = [[-100] * offset + ids[offset:] + [-100] * (width - len(ids))
                  for ids, offset in group]
        yield torch.tensor(inputs), torch.tensor(labels)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--epochs', type=int, default=3)
    parser.add_argument('--batch-size', type=int, default=8)
    parser.add_argument('--threads', type=int, default=8)
    parser.add_argument('--public-data', type=Path)
    parser.add_argument('--adapter', type=Path)
    parser.add_argument('--public-per-group', type=int, default=0)
    parser.add_argument('--learning-rate', type=float, default=3e-4)
    args = parser.parse_args()
    torch.manual_seed(42)
    torch.set_num_threads(args.threads)
    rng = random.Random(42)
    device = 'cuda' if torch.cuda.is_available() else 'cpu'
    dtype = torch.bfloat16
    route_prompt, reply_prompt, weather_prompt = (
        ROOT.parent / 'config/route_prompt.txt'
    ).read_text().splitlines()
    tokenizer = Tokenizer.from_file(str(args.base / 'tokenizer.json'))
    dataset = []
    examples = [(route_prompt, text, label) for text, label in load_rows()]
    prompts = {'reply': reply_prompt, 'weather_city': weather_prompt}
    with (ROOT / 'data/local_answers.jsonl').open() as stream:
        for line in stream:
            row = json.loads(line)
            examples.append((prompts[row['task']], row['text'], row['target']))
    if args.public_data:
        with args.public_data.open() as stream:
            public_rows = [json.loads(line) for line in stream]
        if args.public_per_group:
            groups = {}
            for row in public_rows:
                key = (row['source'], row['task'], row['target'])
                groups.setdefault(key, []).append(row)
            public_rows = []
            for rows in groups.values():
                rng.shuffle(rows)
                public_rows.extend(rows[:args.public_per_group])
        for row in public_rows:
            prompt = route_prompt if row['task'] == 'route' else prompts[row['task']]
            target = LABELS[row['target']] if row['task'] == 'route' else row['target']
            examples.append((prompt, row['text'], target))
    for prompt, text, target in examples:
        prefix, suffix = format_example(prompt, text, target)
        prefix_ids = tokenizer.encode(prefix, add_special_tokens=False).ids
        target_ids = tokenizer.encode(suffix, add_special_tokens=False).ids
        dataset.append((prefix_ids + target_ids, len(prefix_ids)))

    model = AutoModelForCausalLM.from_pretrained(args.base, dtype=dtype).to(device)
    if args.adapter:
        model = PeftModel.from_pretrained(model, args.adapter, is_trainable=True)
    else:
        model = get_peft_model(model, LoraConfig(task_type='CAUSAL_LM', r=16, lora_alpha=32,
                               target_modules=['q_proj', 'k_proj', 'v_proj', 'out_proj',
                                               'w1', 'w2', 'w3']))
    model.config.use_cache = False
    optimizer = torch.optim.AdamW((param for param in model.parameters() if param.requires_grad), lr=args.learning_rate)
    for epoch in range(args.epochs):
        for step, (inputs, labels) in enumerate(batches(dataset, args.batch_size, model.config.pad_token_id, rng), 1):
            inputs, labels = inputs.to(device), labels.to(device)
            # The LM head only needs logits for positions that predict targets.
            hidden = model.base_model.model.model(input_ids=inputs, use_cache=False).last_hidden_state
            active = labels[:, 1:] != -100
            logits = model.base_model.model.lm_head(hidden[:, :-1][active]).float()
            loss = torch.nn.functional.cross_entropy(logits, labels[:, 1:][active])
            loss.backward()
            optimizer.step()
            optimizer.zero_grad(set_to_none=True)
            if step == 1 or step % 10 == 0:
                print(f'epoch={epoch + 1} step={step} loss={loss.item():.3f}', flush=True)
        model.save_pretrained(args.output / f'epoch-{epoch + 1}')


if __name__ == '__main__':
    main()
