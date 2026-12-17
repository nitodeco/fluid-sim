"""One-factor-at-a-time checks on the same physical basin and forcing."""

import argparse
import csv
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--years", type=int, default=100)
    parser.add_argument("--seed", type=int, default=17)
    args = parser.parse_args()
    variants = ["basin", "basin_coarse", "basin_fine", "basin_grid", "basin_dense"]
    subprocess.run(
        ["cmake", "--build", args.build, "--target", *variants],
        stdout=sys.stderr,
        check=True,
    )
    writer = csv.writer(sys.stdout)
    writer.writerow(["variant", "year", "sinuosity", "motion_m", "land_km2",
                     "front_km", "max_abs_balance_error_m3"])
    for variant in variants:
        run = subprocess.run(
            [args.build.resolve() / variant, "--years", str(args.years),
             "--seed", str(args.seed)],
            check=True, stdout=subprocess.PIPE, text=True,
        )
        rows = list(csv.DictReader(run.stdout.splitlines()))
        final = rows[-1]
        if float(final["year"]) != args.years:
            raise RuntimeError(f"{variant} ended early")
        writer.writerow([
            variant, final["year"], final["sinuosity"],
            final["cumulative_mean_bank_motion_m"], final["new_land_km2"],
            final["front_km"], max(abs(float(row["balance_error_m3"])) for row in rows),
        ])


if __name__ == "__main__":
    main()
