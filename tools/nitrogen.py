"""Regenerate src/nitrogen.inc with CoolProp 8.0.0."""
from pathlib import Path
from CoolProp.CoolProp import PropsSI

for index in range(241):
    temperature = 65 + index / 4
    values = [
        PropsSI(key, "T", temperature, "Q", quality, "Nitrogen")
        for key, quality in [("P", 0), ("D", 0), ("D", 1), ("U", 0), ("U", 1)]
    ]
    print("    {" + ", ".join(f"{value:.13g}" for value in values) + "},")

# Interpolate along isotherms from saturation to 3 MPa absolute.
with (Path(__file__).resolve().parents[1] / "src/inlet.inc").open("w") as stream:
    for index in range(235):
        temperature = 65 + index / 4
        saturation = PropsSI("P", "T", temperature, "Q", 0, "Nitrogen")
        for column in range(17):
            pressure = saturation + (3e6 - saturation) * column / 16
            key, value = ("P", pressure) if column else ("Q", 0)
            values = [PropsSI(prop, "T", temperature, key, value, "Nitrogen")
                      for prop in ("D", "H")]
            print("    {" + ", ".join(f"{value:.13g}" for value in values) + "},", file=stream)
