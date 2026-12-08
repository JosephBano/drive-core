import json
import sys
from pathlib import Path


def check_v1(samples):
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


def check_v2(samples):
    # DTC leídos en los pasos 0, 5, 10 y 15: escenarios de 0, 1 y 3 DTC.
    for step, sample in enumerate(samples):
        load = min(step, 20 - step)
        expected_dtcs = [] if step < 10 else ["P0118"] if step < 15 else ["P0118", "P0133", "P0300"]
        assert sample["version"] == 2 and sample["source"] == "simulated", sample
        assert sample["sequence"] == step, sample
        assert sample["rpm"] == 800 + 200 * load, sample
        assert sample["speed_kmh"] == 6 * load, sample
        assert sample["coolant_c"] == 70 + step, sample
        assert abs(sample["battery_v"] - (13.6 + 0.1 * (load // 2))) < 1e-9, sample
        assert sample["gnss"]["valid"] is True, sample
        assert sample["dtcs"] == expected_dtcs, sample


def main():
    args = sys.argv[1:]
    v2 = args[:1] == ["--v2"]
    path = Path(args[-1])
    samples = [json.loads(line) for line in path.read_text().splitlines()]
    assert len(samples) == 20
    (check_v2 if v2 else check_v1)(samples)
    print(f"20 muestras JSONL {'v2' if v2 else 'v1'} verificadas")


if __name__ == "__main__":
    main()
