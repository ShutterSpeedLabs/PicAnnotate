"""Checks the training scripts without a model: templates, parsing, scoring, masks."""
import importlib.util, json, os, pathlib, random, re, sys, types
import numpy as np, jinja2
from jinja2.sandbox import ImmutableSandboxedEnvironment
HERE = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/')
PROJECT = os.path.dirname(os.path.dirname(HERE))
ROOT = PROJECT + '/resources/vlm/'
SCR = sys.argv[1]   # where the export tests wrote: <SCR>/export, /questions, /models
sys.dont_write_bytecode = True
sys.path[:0] = [ROOT + 'common', ROOT + 'chat']
def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m
pg = load('pg', ROOT + 'paligemma/train_paligemma.py'); gm = load('gm', ROOT + 'gemma4/train_gemma4.py'); import vlm_scoring as vs; import vlm_chat_training as vc; qw = load('qw', ROOT + 'qwen/train_qwen.py'); iv = load('iv', ROOT + 'internvl/train_internvl.py'); fl = load('fl', ROOT + 'florence2/train_florence2.py')
fails = checks = 0
def check(ok, what):
    global fails, checks; checks += 1
    if not ok: fails += 1; print('FAIL', what)

# 1. The prompt is the start of the training text for every official Gemma 4 template.
env = ImmutableSandboxedEnvironment(trim_blocks=True, lstrip_blocks=True, extensions=['jinja2.ext.loopcontrols'])
def boom(m): raise RuntimeError(m)
env.globals['raise_exception'] = boom
class Processor:
    def __init__(self, path): self.t = env.from_string(open(path, encoding='utf-8').read())
    def apply_chat_template(self, messages, tokenize=False, add_generation_prompt=False):
        return self.t.render(messages=messages, bos_token='<bos>', add_generation_prompt=add_generation_prompt)
def user(t): return {'role': 'user', 'content': [{'type': 'image'}, {'type': 'text', 'text': t}]}
def said(t): return {'role': 'assistant', 'content': [{'type': 'text', 'text': t}]}
system = {'role': 'system', 'content': [{'type': 'text', 'text': 'when asked to segment ...'}]}
for m in ('E2B', 'E4B', '12B', '26B-A4B', '31B'):
    p = Processor(f'{PROJECT}/tests/data/chat_templates/gemma4_{m}.jinja')
    for answer in ('Yes', '```json\n[{"box_2d":[1,2,3,4],"label":"car"}]\n```'):
        for messages in ([user('Is there a car?'), said(answer)], [system, user('segment car'), said(answer)]):
            prompt, text = vc.training_texts(p, messages)
            check(text.startswith(prompt), f'{m} prompt starts the text')
            check(text[len(prompt):].strip() == answer + '<turn|>', f'{m} trained part is the whole answer: {text[len(prompt):]!r}')
            check(prompt == p.apply_chat_template(messages[:-1], add_generation_prompt=True), f'{m} prompt as generate() sees it')
            check(text.count(vc.EMPTY_THOUGHTS[0]) == (0 if m.startswith('E') else 1), f'{m} thought block')
            check(('when asked' in text) == (len(messages) == 3), f'{m} system message kept')
class Odd(Processor):
    def __init__(self): pass
    def apply_chat_template(self, messages, tokenize=False, add_generation_prompt=False): return 'x' if add_generation_prompt else 'y'
try: vc.training_texts(Odd(), [user('a'), said('b')]); check(False, 'unknown template refused')
except ValueError: check(True, '')

# 2. Exported files read back: the labels scored against themselves are perfect.
class Img: size = (640, 360)
def run_pali(path, change=lambda s: s):
    sc = vs.Scores()
    for line in open(path, encoding='utf-8'):
        s = json.loads(line); t = pg.task_of(s['prefix']); a = change(s['suffix'])
        if t in ('detect', 'read text', 'segment'):
            f = lambda x: [(l, b) for l, b, _ in pg.parse_objects(x)]
            sc.add_boxes(t, f(a), f(s['suffix']))
        elif t == 'keypoints': sc.add_points(t, pg.parse_points(a), pg.parse_points(s['suffix']), (640, 360))
        else: sc.add_text(t, a, s['suffix'])
    return sc
good = run_pali(f'{SCR}/export/f/pali/train.jsonl'); print(good.report())
for name, t in good.tasks.items():
    check(t['points'] == t['near'] and t['exact'] == t['text'] and t['matched'] == t['truth'] == t['pred'], 'perfect ' + name)
check({'detect', 'segment', 'keypoints', 'read text', 'caption'} <= set(good.tasks), 'every task seen')
shift = run_pali(f'{SCR}/export/f/pali/train.jsonl', lambda s: re.sub(r'<loc(\d{4})>', lambda m: '<loc%04d>' % min(1023, int(m[1]) + 400), s))
check(shift.tasks['detect']['matched'] < shift.tasks['detect']['truth'] / 2 and shift.tasks['keypoints']['near'] == 0, 'moved boxes and points score low')
sc = vs.Scores()
for line in open(f'{SCR}/export/f/gemma/train.jsonl', encoding='utf-8'):
    s = json.loads(line); a = s['messages'][-1]['content'][0]['text']
    if s['task'] in ('caption', 'question', 'ocr'): continue
    items = vc.json_items(a); check(items is not None, 'gemma answer reads: ' + a[:60])
    if s['task'] == 'segment': m = gm.masks_of(items); check(len(m) == len(items) and (len(items) > 0 or '[]' in json.dumps(s)), 'outlines'); sc.add_masks('segment', m, m)
    elif s['task'] == 'keypoints': pt = gm.points_of(items); check(pt, 'points'); sc.add_points('keypoints', pt, pt, (640, 360))
    else: b = gm.boxes_of(items); check(len(b) == len(items), 'boxes'); sc.add_boxes(s['task'], b, b)
print(sc.report()); check(all(t['matched'] == t['truth'] for n, t in sc.tasks.items() if n != 'keypoints'), 'gemma perfect')
for bad in ('no list here', '```json\n[{"box_2d": [1, 2', '[1, 2]', '[{"box_2d": "x"}]', '[{"outline": 5, "points": [3]}]'):
    i = vc.json_items(bad) or []; gm.boxes_of(i); gm.masks_of(i); gm.points_of(i); check(True, bad)

# 3. Shuffling keeps the objects.
random.seed(1); s = ' ; '.join('<loc%04d>' % i * 4 + ' c%d' % i for i in range(9)); t = pg.shuffled(s)
check(t != s and sorted(t.split(' ; ')) == sorted(s.split(' ; ')) and pg.shuffled('') == '', 'shuffle')

# 4. Mask codes decode back to the mask they came from.
enc = load('enc', PROJECT + '/tools/paligemma_mask_encoder.py'); npz = os.environ.get('PICANNOTATE_VAE', os.path.dirname(PROJECT) + '/PicAnnotate-models/vae-oid.npz')
masks_too = os.path.exists(npz)   # Google's file, 0.1 GB, is not with the project
y, x = np.mgrid[0:64, 0:64] / 63.0
shapes = {'disc': (x - .5) ** 2 + (y - .5) ** 2 < .24, 'triangle': y > abs(x - .5) * 2, 'left half': x < .5, 'ring': abs(np.hypot(x - .5, y - .5) - .38) < .11, 'full': np.ones((64, 64), bool)}
if masks_too:
    ck = np.load(npz); dec = pg.MaskDecoder(npz); ious = {}
    for n, m in shapes.items(): d = dec(enc.encode(ck, m.astype(float))); ious[n] = vs.mask_iou(d > .5, m)
    print('   mask codes back to masks:', {k: round(v, 3) for k, v in ious.items()}); check(min(ious.values()) > .8, 'masks survive the codes')
a, b = vs.patch_mask(shapes['disc'].astype(float), (.1, .1, .5, .5)), vs.patch_mask(shapes['disc'].astype(float), (.12, .1, .52, .5)); check(.8 < vs.mask_iou(a, b) < 1, 'masks in place'); check(vs.mask_iou(a, vs.patch_mask(np.ones((64, 64)), (.6, .6, .9, .9))) == 0, 'apart')
sq = vs.polygon_mask([[(.25, .25), (.25, .75), (.75, .75), (.75, .25)]]); check(abs(sq.mean() - .25) < .01, 'polygon area')
# 5. Numbers in the report.
s = vs.Scores(); s.add_boxes('d', [('car', (0, 0, .5, .5)), ('car', (.6, .6, .7, .7))], [('car', (0, 0, .5, .5)), ('car', (0, .5, .5, 1)), ('bus', (.6, .6, .7, .7))]); s.add_boxes('d', [], [], True); s.add_boxes('d', [], [], False)
check('precision 0.500  recall 0.333  F1 0.400  mean overlap 1.000  (1 answers could not be read)' in s.report(), s.report())
s = vs.Scores(); s.add_boxes('e', [], []); check('precision 1.000  recall 1.000' in s.report(), 'empty and right')
# stage 2: questions from boxes, phrases by box and outline, and the yes-or-no line of the scores
seen = set()
for line in open(f'{SCR}/questions/pali/train.jsonl', encoding='utf-8'):
    s = json.loads(line); seen.add(s['task']); t = pg.task_of(s['prefix'])
    check(t == {'question': 'answer', 'detect': 'detect', 'refer': 'detect', 'region': 'caption', 'segment': 'segment'}[s['task'].split('_')[0]], 'kind of ' + s['prefix'])
check({'question_present', 'question_count', 'question_side', 'refer', 'detect_all'} <= seen, 'all kinds there')
kinds = {json.loads(l)['prefix'].split(' ')[0]: json.loads(l) for l in open(f'{SCR}/questions/ph_p/train.jsonl', encoding='utf-8')}
check(len(pg.parse_objects(kinds['segment']['suffix'])) <= 1, 'outline by phrase read back')
sc = vs.Scores()
for want, got in (('yes', 'yes'), ('no', 'yes'), ('no', 'Yes.'), ('नहीं', 'हाँ'), ('हाँ', 'हाँ'), ('3', '3')): sc.add_text('question_present', got, want)
line = sc.report(); check('said yes 5 times, right would be 2 of 5' in line, 'always yes shows: ' + line)
sc = vs.Scores(); sc.add_text('question_count', '3', '3'); check('said yes' not in sc.report(), 'no yes line for numbers')
src = open(ROOT + 'chat/vlm_chat_training.py', encoding='utf-8').read(); check('"refer_segment"' in src, 'Gemma scores outlines by phrase as masks')

# stage 3: every exported file read back by its own script scores perfectly, and wrong answers do not
def perfect(name, sc):
    for n, k in sc.tasks.items(): check(k['matched'] == k['truth'] == k['pred'] and k['near'] == k['points'] and k['exact'] == k['text'], f'{name} {n} perfect'); check(k['unread'] == 0, f'{name} {n} readable')
for name, fam in (('qwen', qw.Qwen()), ('internvl', iv.InternVL()), ('gemma4', gm.Gemma4())):
    sc, moved = vs.Scores(), vs.Scores()
    for line in open(f'{SCR}/models/{name}/train.jsonl', encoding='utf-8'):
        s = json.loads(line); a = s['messages'][-1]['content'][0]['text']; t = s['task']
        if not t.startswith(('detect', 'refer', 'region_text', 'segment', 'keypoints')): sc.add_text(t, a, a); continue
        w = fam.parse(a); check(w is not None, f'{name} reads {a[:60]!r}')
        if w is None: continue
        if t in ('segment', 'refer_segment'): sc.add_masks(t, w.masks, w.masks)
        elif t == 'keypoints': check(len(w.points) > 0, name + ' points'); sc.add_points(t, w.points, w.points, (1000, 500))
        else: sc.add_boxes(t, w.boxes, w.boxes); check(all(0 <= v <= 1 and b[0] < b[2] and b[1] < b[3] for _, b in w.boxes for v in b), name + ' box order')
    perfect(name, sc); print(sc.report())
q = qw.Qwen().parse('```json\n[\n\t{"bbox_2d": [100, 200, 300, 400], "label": "car"}\n]\n```'); check(q.boxes == [('car', (.2, .1, .4, .3))], 'Qwen x first'); check(qw.Qwen().parse('no') is None and qw.Qwen().parse('```json\n[]\n```') == vc.Answer([], (), []), 'Qwen none')
v = iv.InternVL(); check(v.parse('<ref>car</ref><box>[[100, 200, 300, 400], [0, 0, 10, 10]]</box>').boxes == [('car', (.2, .1, .4, .3)), ('car', (0, 0, .01, .01))], 'InternVL x first'); check(v.parse('None') == vc.Answer() and v.parse('rubbish') is None and v.parse('<ref>car</ref><box>[[1, 2</box>').boxes == [], 'InternVL odd answers')
sc = vs.Scores()
for line in open(f'{SCR}/models/florence2/train.jsonl', encoding='utf-8'):
    s = json.loads(line); a, t = s['suffix'], s['task']
    if t in ('segment', 'refer_segment'): m = fl.masks_of(a); check(len(m) == max(1, a.count('<poly>')) if a else m == [], 'Florence outlines'); sc.add_masks(t, m, m)
    elif t.startswith(('detect', 'refer', 'region_text')): b = fl.boxes_of(a, 4 if t == 'region_text' else 2); check(len(b) * (8 if t == 'region_text' else 4) == a.count('<loc_'), 'Florence boxes ' + a[:60]); sc.add_boxes(t, b, b)
    else: sc.add_text(t, a, a)
perfect('florence2', sc); print(sc.report()); check(fl.boxes_of('car<loc_100><loc_200><loc_300><loc_400>')[0][1][0] == .2005, 'middle of the bin')

# 6. Clips, several images, longer chats, and what a run leaves behind.
import argparse, tempfile, torch, vlm_run
text = lambda t: {'type': 'text', 'text': t}
user, said = lambda *c: {'role': 'user', 'content': list(c)}, lambda t: {'role': 'assistant', 'content': [text(t)]}
image, clip = {'type': 'image', 'image': 'i.png'}, {'type': 'video', 'frames': ['i.png'] * 5, 'rate': 2.0}
chat = {'task': 'clip', 'messages': [user(clip, text('a?')), said('A'), user(text('b?')), said('B'), user(text('c?')), said('C')]}
one, two = {'task': 'q', 'messages': [user(image, text('q?')), said('Q')]}, {'task': 'images', 'messages': [user(image, image, text('q?')), said('Q')]}
turns = vc.turn_by_turn([chat, one])
check([len(t['messages']) for t in turns] == [2, 4, 6, 2] and [t['messages'][-1]['content'][0]['text'] for t in turns] == ['A', 'B', 'C', 'Q'], 'a sample for each answer')
check(len({vc.kind_of(s) for s in (chat, one, two)}) == 3, 'three kinds')
pool = [chat] * 5 + [one] * 11 + [two] * 3
for batch in (1, 2, 4):
    sampler = vc.SameKind(pool, batch); order = list(sampler)
    check(len(order) == len(sampler) and set(order) == set(range(len(pool))), f'every sample is used, {batch} at once')
    check(all(len({vc.kind_of(pool[i]) for i in order[k:k + batch]}) == 1 for k in range(0, len(order), batch)), f'one kind in a batch of {batch}')
with tempfile.TemporaryDirectory() as folder:
    from PIL import Image
    Image.new('RGB', (900, 300), (9, 90, 9)).save(folder + '/i.png')
    messages, media = vc.split_sample(folder, chat, 448)
    check(len(media.clips) == 1 and len(media.clips[0]) == 5 and media.clips[0][0].size == (448, 149) and media.rates == [2.0] and not media.images, 'frames of a clip')
    check(messages[0]['content'][0] == {'type': 'video'}, 'a place for the clip')
    p = argparse.ArgumentParser(); p.add_argument('--output'); p.add_argument('--steps', type=int, default=-1); vlm_run.add_arguments(p)
    args = p.parse_args(['--output', folder + '/out']); os.makedirs(folder + '/out'); open(folder + '/out/STOP', 'w').close()
    run = vlm_run.Run(args, vlm_run.Card()); check(not os.path.exists(folder + '/out/STOP'), 'an old request to stop is forgotten'); check(run.saving()['save_strategy'] == 'epoch' and run.checkpoint() is None, 'a checkpoint every epoch')
    with run.answers('val') as a: a.add({'task': 'detect_all', 'about': {'frame': 1}}, 'p', 'w', 'g', True, [('car', (0, .1, .5, 1))], 1)
    row = json.loads(open(folder + '/out/answers_val.jsonl', encoding='utf-8').read()); check(row['boxes'] == [{'label': 'car', 'box': [0, .1, .5, 1]}] and row['right'] is True and row['about'] == {'frame': 1}, 'answers are kept')
    try:
        with run.answers('val') as a: a.add({}, '', '', '', False); raise KeyError
    except KeyError: pass
    check(json.loads(open(folder + '/out/answers_val.jsonl', encoding='utf-8').readline())['task'] == 'detect_all' and not os.path.exists(folder + '/out/answers_val.jsonl.part'), 'the last answers stay when scoring is cut short')
# Photos of phones: stored lying on their side with a mark to turn them, and labelled upright.
with tempfile.TemporaryDirectory() as folder:
    lying = Image.new('RGB', (80, 40), (255, 0, 0)); lying.paste((0, 0, 255), (40, 0, 80, 40)); mark = Image.Exif(); mark[0x0112] = 6
    lying.save(folder + '/phone.jpg', quality=95, exif=mark)
    for name, script in (('chat', vc), ('Florence-2', fl), ('PaliGemma', pg)):
        photo = script.load_image(folder, 'phone.jpg'); top, bottom = photo.getpixel((20, 10)), photo.getpixel((20, 70)) if photo.size == (40, 80) else (0, 0, 0)
        check(photo.size == (40, 80) and photo.mode == 'RGB' and top[0] > 200 and bottom[2] > 200, f'{name}: a photo of a phone is upright: {photo.size}')
s = vs.Scores(); check(s.add_boxes('d', [('car', (0, 0, 1, 1))], [('car', (0, 0, 1, 1))]) and not s.add_boxes('d', [], [('car', (0, 0, 1, 1))]) and s.add_text('t', 'a', 'a ') and not s.add_text('t', 'a', 'b'), 'right or not')
check(s.table()[0]['recall'] == .5 and s.table()[1]['exact'] == .5, 'the table for the Train window')
# Every maker's card, pretended.
import types, torch
def pretend(kind, bf16=True):
    module = types.SimpleNamespace(is_available=lambda: True, is_bf16_supported=lambda: bf16, max_memory_allocated=lambda: 3 * 2 ** 30,
                                   get_device_properties=lambda i: types.SimpleNamespace(name='A card', total_memory=16 * 2 ** 30))
    absent = types.SimpleNamespace(is_available=lambda: False)
    mps = types.SimpleNamespace(recommended_max_memory=lambda: 12 * 2 ** 30, driver_allocated_memory=lambda: 2 ** 30)
    fake = types.SimpleNamespace(cuda=module if kind == 'cuda' else absent, xpu=module if kind == 'xpu' else absent, mps=mps,
                                 backends=types.SimpleNamespace(mps=module if kind == 'mps' else absent),
                                 bfloat16=torch.bfloat16, float16=torch.float16, float32=torch.float32)
    real, sys.modules['torch'] = sys.modules['torch'], fake
    try: return vlm_run.Card(), fake
    finally: sys.modules['torch'] = real
for kind, bf16, dtype, precision, where, memory, used in (
        ('cuda', True, torch.bfloat16, {'bf16': True}, {'': 0}, 16, 3), ('cuda', False, torch.float16, {'fp16': True}, {'': 0}, 16, 3),
        ('xpu', True, torch.bfloat16, {'bf16': True}, {'': 'xpu:0'}, 16, 3), ('mps', True, torch.bfloat16, {}, {'': 'mps'}, 12, 1),
        ('none', True, torch.float32, {}, None, 0, 0)):
    card, fake = pretend(kind, bf16)
    check((card.dtype, card.precision(), card.device_map, card.memory, card.used()) == (dtype, precision, where, memory, used), f'training on {kind}, bf16 {bf16}')
    check(card.device == {'none': 'cpu'}.get(kind, kind), f'the place for {kind}')
# Looking at held-out samples while training: with every checkpoint, always the same ones, and the best is kept.
def watching(held, **more):
    import tempfile
    told = types.SimpleNamespace(**{'output': tempfile.mkdtemp(), 'progress': False, 'save_steps': 0, 'steps': -1, 'resume': False, 'keep_last': False, **more})
    run = vr.Run(told, None); return run.watching(held), run
import vlm_run as vr
(kept, looked), run = watching(list(range(500))); (_, again), _ = watching(list(range(500)))
check(len(looked) == 64 and looked == again and kept['load_best_model_at_end'] and kept['eval_strategy'] == kept['save_strategy'] == 'epoch' and not kept['greater_is_better'], 'the best version is looked for')
(kept, looked), _ = watching(list(range(5)), save_steps=20); check(len(looked) == 5 and kept['eval_steps'] == kept['save_steps'] == 20 and kept['eval_strategy'] == 'steps', 'every so many steps')
for more in ({'steps': 10}, {'keep_last': True}): (kept, looked), _ = watching(list(range(50)), **more); check(looked is None and 'eval_strategy' not in kept, f'no looking with {more}')
(kept, looked), _ = watching([]); check(looked is None and kept['save_strategy'] == 'epoch', 'nothing held out')
if importlib.util.find_spec('transformers') is None: sys.modules['transformers'] = types.SimpleNamespace(TrainerCallback=object)
said = []; run.say = lambda event, **values: said.append((event, values)); reports = run.callback()
reports.on_evaluate(None, types.SimpleNamespace(epoch=1.0, global_step=30), None, metrics={'eval_loss': 0.51234567})
reports.on_train_end(types.SimpleNamespace(load_best_model_at_end=True), types.SimpleNamespace(best_model_checkpoint='out/checkpoint-30', best_metric=0.5), None)
check(said == [('measured', {'epoch': 1.0, 'step': 30, 'value': 0.51235, 'what': 'loss'}), ('best', {'step': 30, 'value': 0.5})], 'what is told: ' + str(said))
# Classes of images: float16 loses small gradients unless they are made larger, bfloat16 does not.
tc = load('tc', PROJECT + '/resources/detector/train_classes.py')
def card(supported): return types.SimpleNamespace(cuda=types.SimpleNamespace(is_bf16_supported=supported), bfloat16='bfloat16', float16='float16')
check(tc.short_numbers(card(lambda including_emulation=True: True), 'cuda') == ('bfloat16', False) and tc.short_numbers(card(lambda: True), 'cuda') == ('bfloat16', False), 'classes on a card with bfloat16')
check(tc.short_numbers(card(lambda including_emulation=True: including_emulation), 'cuda') == ('float16', True) and tc.short_numbers(card(lambda: False), 'cuda') == ('float16', True), 'classes on an older card')
check(tc.short_numbers(card(lambda: True), 'cpu') == (None, False) and tc.short_numbers(card(lambda: True), 'mps') == (None, False), 'classes without an NVIDIA card')
src = open(PROJECT + '/resources/detector/train_classes.py', encoding='utf-8').read(); check(0 < src.index('scaler.scale(loss).backward()') < src.index('scaler.unscale_(optimizer)') < src.index('clip_grad_norm_(') < src.index('scaler.step(optimizer)') < src.index('scaler.update()'), 'gradients are made larger, and small again before they are limited')
# Classes: several processes for many images only, and what they get can be sent to them.
import pickle
check(tc.readers_for(200) == 0 and 0 <= tc.readers_for(50000) <= 8, 'readers of images')
tc_images = tc.Images([{'image': 'a.png', 'classes': ['x']}], None, ['x', 'y'], pathlib.Path('.')); sys.modules['tc'] = tc
check(len(pickle.loads(pickle.dumps(tc_images))) == 1 and 'def __getitem__' not in src[src.index('def main()'):], 'images for other processes')
# Detectors: a limit on Windows, where a full card does not always say that it is full.
td = load('td', PROJECT + '/resources/detector/train_detector.py')
def limit(system, device=None, there=True):
    told = []
    fake = types.ModuleType('torch'); fake.cuda = types.SimpleNamespace(is_available=lambda: there, mem_get_info=lambda: (6 << 30, 8 << 30), memory_reserved=lambda: 1 << 30, set_per_process_memory_fraction=told.append)
    real = td.os, sys.modules.get('torch'); td.os = types.SimpleNamespace(name=system); td.ARGS = types.SimpleNamespace(device=device); sys.modules['torch'] = fake
    try: td.keep_below_the_brim()
    finally:
        td.os = real[0]; sys.modules.pop('torch')
        if real[1]: sys.modules['torch'] = real[1]
    return [round(share, 4) for share in told]
check(limit('nt') == [round(0.95 * 7 / 8, 4)], 'a limit below what is free: ' + str(limit('nt')))
check(limit('posix') == limit('nt', 'cpu') == limit('nt', None, False) == [], 'no limit elsewhere')
# The PyTorch for another computer: one that its NVIDIA driver can run, or nothing at all.
me = load('me', PROJECT + '/resources/remote/make_environment.py')
def build(told, system='linux', there=('nvidia-smi',)):
    def run(*_, **__):
        if told is None: raise OSError('gone')
        return types.SimpleNamespace(stdout=told)
    real = me.shutil, me.subprocess, me.sys
    me.shutil = types.SimpleNamespace(which=lambda name: name if name in there else None)
    me.subprocess = types.SimpleNamespace(run=run, SubprocessError=real[1].SubprocessError)
    me.sys = types.SimpleNamespace(platform=system, exit=sys.exit)
    try: return me.card()
    except SystemExit as why: return str(why)
    finally: me.shutil, me.subprocess, me.sys = real
check(build('580.65.06\n') == build('595.71\n595.71\n', 'win32') == 'cu132', 'a new driver')
check(build('579.99\n') == build('535.183.01\n') == build('550.54.14\n550.54.14\n', 'win32') == 'cu128', 'an older driver gets an older CUDA')
check('470' in build('470.256.02\n') and '580' in build('470.256.02\n'), 'a driver that is too old for any: ' + build('470.256.02\n'))
check(build('NVIDIA-SMI has failed because it could not communicate with the NVIDIA driver.\n') == build('') == build(None) == 'cu132', 'a driver that does not say')
check(build('580.65\n', 'darwin') == '' and build(None, there=('rocminfo',)) == 'rocm10.2' and build(None, 'win32', ()) == '', 'without an NVIDIA card')
print(f'{checks} checks, {fails} failures'); sys.exit(1 if fails else 0)
