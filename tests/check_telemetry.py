import json
import sys
from pathlib import Path

samples = [json.loads(line) for line in Path(sys.argv[1]).read_text().splitlines()]
assert len(samples) == 20
for step, sample in enumerate(samples):
    load = min(step, 20 - step)
    assert sample == {
        "version": 1,
        "source": "simulated",
        "sequence": step,
        "rpm": 800 + 200 * load,
        "speed_kmh": 6 * load,
        "coolant_c": 70 + step,
    }, sample

print("20 muestras JSONL verificadas")
