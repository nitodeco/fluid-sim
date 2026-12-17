"""Regenerate src/nitrogen.inc with CoolProp 8.0.0."""
from CoolProp.CoolProp import PropsSI

for index in range(241):
    temperature = 65 + index / 4
    values = [
        PropsSI(key, "T", temperature, "Q", quality, "Nitrogen")
        for key, quality in [("P", 0), ("D", 0), ("D", 1), ("U", 0), ("U", 1)]
    ]
    print("    {" + ", ".join(f"{value:.13g}" for value in values) + "},")
