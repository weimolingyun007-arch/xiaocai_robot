#!/usr/bin/env python3
"""Prepare bounded XiaoCai examples from separately downloaded public datasets."""
import argparse
import collections
import json
import random
import re
import zipfile
from pathlib import Path

import pyarrow.parquet as pq

MASSIVE = {'weather_query': 'weather', 'play_music': 'music_play',
           'music_query': 'music_status', 'audio_volume_up': 'volume_up',
           'audio_volume_down': 'volume_down', 'datetime_query': 'time',
           'general_greet': 'chat'}
XING = {'继续播放': 'music_resume', '停止播放': 'music_stop', '查询天气': 'weather',
        '播放上一首': 'music_previous', '播放下一首': 'music_next',
        '播放音乐': 'music_play', '调大手机音量': 'volume_up', '调小手机音量': 'volume_down'}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    rng = random.Random(42)
    samples = collections.defaultdict(dict)
    tests = []
    def add(task, text, target, origin):
        text = text.strip()
        if text and len(text) <= 100 and target:
            samples[(origin, task, target)].setdefault(text, {'task': task, 'text': text, 'target': target, 'source': origin})
    for line in (args.source / '1.1/data/zh-CN.jsonl').open():
        row = json.loads(line)
        intent, text, part = row['intent'], row['utt'], row['partition']
        if intent not in MASSIVE:
            continue
        if intent == 'datetime_query' and any(w in text for w in ['东京','伦敦','纽约','国外','地区','时区','巴黎','新加坡']):
            continue
        label = MASSIVE[intent]
        if part != 'train':
            tests.append({'source': 'massive', 'split': part, 'task': 'route', 'text': text, 'target': label})
            continue
        add('route', text, label, 'massive')
        if intent == 'weather_query':
            places = re.findall(r'\[place_name\s*:\s*(.*?)\]', row['annot_utt'])
            if len(places) == 1 and places[0] in text:
                add('weather_city', text, places[0], 'massive')
    for row in json.load((args.source / 'xing.json').open()):
        try:
            output = json.loads(row['output'])
            text = row['dialogs'][-1]['content']
            if len(output) == 1 and output[0]['category'] in XING:
                add('route', text, XING[output[0]['category']], 'xingchen')
        except (KeyError, ValueError, IndexError, TypeError):
            continue
    for row in json.load((args.source / 'glaive.json').open()):
        turns = row['conversations']
        for current, nxt in zip(turns, turns[1:]):
            if current.get('from') == 'human' and nxt.get('from') == 'function_call':
                try: name = json.loads(nxt['value'])['name']
                except (KeyError, ValueError, TypeError): continue
                label = 'music_play' if name == 'play_music' and not any(x in current['value'] for x in ['分钟', '小时', '定时']) else 'cloud'
                add('route', current['value'], label, 'glaive')
    for row in pq.read_table(args.source / 'smalltalk.parquet').to_pylist():
        turns = row['messages']
        for current, nxt in zip(turns, turns[1:]):
            if current.get('role') == 'user' and nxt.get('role') == 'assistant':
                text, answer = current['content'].strip(), nxt['content'].strip()
                if len(text) <= 25 and len(answer) <= 45 and any(w in text for w in ['你好','谢谢','再见','早上好','晚安']):
                    add('reply', text, answer, 'smalltalk')
    with zipfile.ZipFile(args.source / 'crosswoz-train.zip') as archive:
        dialogs = json.load(archive.open('train.json'))
    for row in dialogs.values():
        for turn in row['messages'][:1]:
            if turn.get('role') == 'usr' and any(w in turn['content'] for w in ['景点','酒店','餐馆','路线','推荐']):
                add('route', turn['content'], 'cloud', 'crosswoz')
    selected = []
    for group, rows in sorted(samples.items()):
        values = list(rows.values())
        rng.shuffle(values)
        limit = 120 if group[1] == 'route' else 80
        selected.extend(values[:limit])
    rng.shuffle(selected)
    args.output.mkdir(parents=True, exist_ok=True)
    for filename, rows in [('public_train.jsonl', selected), ('massive_evaluation.jsonl', tests)]:
        with (args.output / filename).open('w') as out:
            for row in rows: out.write(json.dumps(row, ensure_ascii=False) + '\n')
    print('training', len(selected), collections.Counter((r['source'], r['task']) for r in selected))
    print('massive held out', len(tests))

if __name__ == '__main__': main()
