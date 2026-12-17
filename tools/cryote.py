"""Reproduce the NASA CRYOTE-2 endpoint comparison from a built refuel binary."""
import csv
import io
import math
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
binary = Path(sys.argv[1]).resolve()
area = 0.8 * math.pi / 4 * (3.3**2 + 4.1**2 + 2.3**2)
errors = []
print("test,stop,time_s,initial_liquid_error_kg,initial_vapor_error_kg,pressure_error_kpa,fill_error_pp,wall_error_k")
with (root / "examples/cryote2.csv").open() as source, tempfile.TemporaryDirectory() as work:
    for case in csv.DictReader(source):
        inputs = dict(volume_l=216, area_mm2=area, valve_pct=100,
                      inlet_k=case["median_inlet_k"], supply_kpa=case["mean_inlet_kpa"],
                      initial_kpa=case["initial_kpa"], wall_k=case["wall_k"],
                      fill_pct=case["fill_pct"], duration_s=case["duration_s"],
                      line_w=0, heat_w=0, target_pct=99, limit_kpa=1000)
        path = Path(work) / "ground.case"
        path.write_text("".join(f"{key}={value}\n" for key, value in inputs.items()))
        result = subprocess.run([binary, path, "1"], capture_output=True, text=True)
        if result.returncode not in (0, 2):
            sys.exit(result.stderr)
        rows = list(csv.DictReader(io.StringIO(result.stdout)))
        start, end = rows[0], rows[-1]
        complete = end["status"] == "duration"
        err = [float(start[key])-float(case[key]) for key in ("liquid_kg","vapor_kg")]
        for key in ("pressure_kpa","fill_pct","wall_k"):
            reference = "final_kpa" if key=="pressure_kpa" else "final_"+key
            err.append(float(end[key])-float(case[reference]) if complete else math.nan)
        print(case["test"],end["status"],end["time_s"],*(round(x,4) for x in err),sep=",")
        errors.append(err)
print("MAE (completed endpoints only)",*(round(statistics.mean(abs(x) for x in col if math.isfinite(x)),4) for col in zip(*errors)),file=sys.stderr)
with (root / "examples/cryote2.csv").open() as source, tempfile.TemporaryDirectory() as work:
    cases = list(csv.DictReader(source))
    path = Path(work) / "measurements.csv"
    with path.open("w") as stream:
        print("time_s,pressure_kpa,receiver_kg,source_kg", file=stream)
        for index, row in enumerate(cases):
            mass = float(row["liquid_kg"]) + float(row["vapor_kg"])
            print(index, row["initial_kpa"], mass, 0, sep=",", file=stream)
    audit = subprocess.check_output([binary, "--audit", "216", path], text=True)
    differences = [abs(float(sample["fill_pct"]) - float(row["fill_pct"]))
                   for sample, row in zip(csv.DictReader(io.StringIO(audit)), cases, strict=True)]
    print("Initial fill reconstruction MAE (percentage points)", statistics.mean(differences),
          "max", max(differences), file=sys.stderr)
