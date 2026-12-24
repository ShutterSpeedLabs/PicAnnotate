"""Time and memory of SAM 3's image encoder with ONNX Runtime's ways to handle memory, on
one computer, one after another. For the choice in ai/onnxsession.cpp.

    python arena.py MODEL.onnx            each way in a process of its own
"""
import resource, subprocess, sys, time

import numpy as np
import onnxruntime as ort

WAYS = ["arena", "no arena", "no arena, no pattern", "tight arena", "arena, shrinks"]
model = sys.argv[1]
if len(sys.argv) == 2:
    print("ONNX Runtime", ort.__version__)
    for way in WAYS + WAYS[:2]:      # the first two again: a computer changes its speed
        subprocess.run([sys.executable, __file__, model, way], check=False)
    sys.exit()

way = sys.argv[2]
options, run = ort.SessionOptions(), ort.RunOptions()
if way.startswith("no arena"):
    options.enable_cpu_mem_arena = False
if way.endswith("no pattern"):
    options.enable_mem_pattern = False
if way == "tight arena":
    # Takes what is asked for and not the next power of two.
    ort.create_and_register_allocator(
        ort.OrtMemoryInfo("Cpu", ort.OrtAllocatorType.ORT_ARENA_ALLOCATOR, 0, ort.OrtMemType.DEFAULT),
        ort.OrtArenaCfg(0, 1, -1, -1))
    options.add_session_config_entry("session.use_env_allocators", "1")
if way == "arena, shrinks":
    run.add_run_config_entry("memory.enable_memory_arena_shrinkage", "cpu:0")
session = ort.InferenceSession(model, options, providers=["CPUExecutionProvider"])
pixels = np.random.RandomState(1).rand(1, 3, 1008, 1008).astype(np.float32) * 2 - 1
times = []
for _ in range(2):
    began = time.time()
    session.run(None, {"pixel_values": pixels}, run)
    times.append(time.time() - began)
now = int(open("/proc/self/statm").read().split()[1]) * 4096 / 1e9
print(f"  {way:22s} first {times[0]:5.1f} s, second {times[1]:5.1f} s, peak "
      f"{resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1e6:4.1f} GB, afterwards {now:4.1f} GB", flush=True)
