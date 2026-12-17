# /// script
# requires-python = ">=3.11,<3.13"
# dependencies = ["numpy==2.4.6", "scipy==1.17.1", "rasterio==1.4.4", "pyproj==3.7.2", "scikit-image==0.26.0"]
# ///
"""Reproject the Krka watershed window and reconstruct its hydraulic geometry."""

import argparse
import json
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import quote

import numpy as np
import rasterio
from pyproj import Transformer
from rasterio.transform import from_origin
from rasterio.warp import Resampling, reproject
from scipy import ndimage as ndi
from scipy.io import netcdf_file
from scipy.optimize import isotonic_regression
from skimage.graph import route_through_array

DX = 20
NX, NZ = 2100, 2400
WEST, NORTH = 562000, 4882000
GRID = from_origin(WEST, NORTH, DX, DX)
UTM = "EPSG:32633"
project = Transformer.from_crs(4326, UTM, always_xy=True)
geographic = Transformer.from_crs(UTM, 4326, always_xy=True)
SOURCE = (16.2353325, 44.0424448)
MOUTH = (15.856, 43.7205)


def index(lon, lat):
    x, y = project.transform(lon, lat)
    return int((NORTH - y) / DX), int((x - WEST) / DX)


def read(path, bands=(1,), method=Resampling.bilinear):
    with rasterio.open(path) as src:
        grid = np.full((len(bands), NZ, NX), np.nan, np.float32)
        reproject(
            rasterio.band(src, bands),
            grid,
            dst_transform=GRID,
            dst_crs=UTM,
            dst_nodata=np.nan,
            resampling=method,
        )
        return grid.squeeze()


def terrain(folder):
    ground = np.full((NZ, NX), np.nan, np.float32)
    for name in ["43", "44", "43w", "44w"]:
        ground = np.fmax(ground, read(folder / (name + ".tif")))
    assert np.isfinite(ground).all()
    return ground


# Three measured confluences constrain the unresolved Knin floodplain.
CONFLUENCES = [
    (16.2085488, 44.0282333),
    (16.198512, 44.0309901),
    (16.1691442, 44.0472231),
]
FALLS = {
    "Bilusica": (16.0689261, 44.0131446),
    "Brljan": (16.0345245, 44.0123012),
    "Manojlovac": (16.0250913, 44.0148102),
    "Rosnjak": (16.0283263, 44.0072743),
    "Miljacka": (16.0198682, 44.0035687),
    "Roski": (15.9750672, 43.903745),
    "Skradinski": (15.9639962, 43.8051495),
}


def acquire(folder):
    folder.mkdir(parents=True, exist_ok=True)
    urls = {}
    for lat in [43, 44]:
        for lon in [15, 16]:
            stem = f"Copernicus_DSM_COG_10_N{lat}_00_E0{lon}_00_DEM"
            urls[str(lat) + ("w" if lon == 15 else "") + ".tif"] = (
                f"https://copernicus-dem-30m.s3.amazonaws.com/{stem}/{stem}.tif"
            )
    optical = "https://sentinel-cogs.s3.us-west-2.amazonaws.com/sentinel-s2-l2a-cogs/33/T/WJ/2025/"
    for band in ["B03", "B08", "TCI", "SCL"]:
        urls[band + ".tif"] = optical + "6/S2C_33TWJ_20250615_0_L2A/" + band + ".tif"
    urls["august.tif"] = optical + "8/S2B_33TWJ_20250809_0_L2A/SCL.tif"
    query = ",".join(
        field + "[(43.60):1:(43.92)][(15.70):1:(16.10)]"
        for field in ["elevation", "interpolation_flag", "value_count"]
    )
    urls["seabed.nc"] = (
        "https://erddap.emodnet.eu/erddap/griddap/bathymetry_dtm_2024.nc?"
        + quote(query, safe="")
    )

    def fetch(name):
        output = folder / name
        if not output.exists():
            print("Downloading", name, flush=True)
            partial = output.with_suffix(".partial")
            urllib.request.urlretrieve(urls[name], partial)
            partial.replace(output)

    with ThreadPoolExecutor(4) as pool:
        list(pool.map(fetch, urls))


def optical(folder):
    def band(name):
        with rasterio.open(folder / (name + ".tif")) as src:
            window = src.window(WEST, NORTH - NZ * DX, WEST + NX * DX, NORTH)
            return src.read(1, window=window).astype("f")

    green, nir = band("B03"), band("B08")
    ndwi = (green - nir) / (green + nir + 0.01)
    strength = ndwi.reshape(NZ, 2, NX, 2).max((1, 3))
    rgb = (
        read(folder / "TCI.tif", (1, 2, 3), Resampling.average)
        .transpose(1, 2, 0)
        .astype("B")
    )
    scl = read(folder / "SCL.tif", method=Resampling.nearest)
    return strength, rgb, scl


def route(ground, wet, strength, scl):
    width = ndi.distance_transform_edt(wet)
    valley = ndi.maximum_filter(ground, 51) - ground
    cost = np.where(
        wet,
        1 + 3 / np.maximum(1, width),
        20 / (1 + valley * 0.04)
        + np.minimum(40, ground - ndi.minimum_filter(ground, 5)) * 1.4,
    )
    cost *= np.where((~wet) & (strength > -0.25), 0.5, 1.0)
    cost *= np.where((scl == 5) & (~wet), 2.0, 1.0)
    path = []
    previous = index(*SOURCE)
    for point in CONFLUENCES + [MOUTH]:
        end = index(*point)
        segment, _ = route_through_array(cost, previous, end)
        path.extend(segment[:-1])
        previous = end
    path.append(previous)
    return np.array(path)


def marine_survey(folder):
    with netcdf_file(folder / "seabed.nc", mmap=False) as ds:
        y, x, h, flag = [
            ds.variables[k][:]
            for k in ("latitude", "longitude", "elevation", "interpolation_flag")
        ]
        measured = np.where((flag == 0) & (h < 0), -h, np.nan).astype("f")
        out = np.full((NZ, NX), np.nan, dtype="f")
        spacing = x[1] - x[0]
        reproject(
            measured[::-1],
            out,
            src_transform=from_origin(
                x[0] - spacing / 2, y[-1] + spacing / 2, spacing, spacing
            ),
            src_crs="EPSG:4326",
            src_nodata=np.nan,
            dst_transform=GRID,
            dst_crs=UTM,
            dst_nodata=np.nan,
            resampling=Resampling.bilinear,
        )
        return out


def nearest(path, lonlat):
    return int(np.argmin(np.sum((path - index(*lonlat)) ** 2, axis=1)))


def build(folder):
    ground = terrain(folder)
    strength, rgb, scl = optical(folder)
    wet = (strength > 0) | (scl == 6)
    path = route(ground, wet, strength, scl)
    z, x = path.T
    smoothed = ndi.gaussian_filter1d(path.astype(float), 1.5, axis=0, mode="nearest")
    length = np.r_[0, np.cumsum(np.linalg.norm(np.diff(smoothed, axis=0), axis=1)) * DX]
    samples = ndi.percentile_filter(ground, 15, size=3)[z, x]
    raw = ndi.percentile_filter(samples, 15, size=17)
    stage = isotonic_regression(np.clip(raw, 0, 224), increasing=False).x.copy()
    stage[0] = 224
    stage[stage < 1] = 0
    stage = ndi.gaussian_filter1d(stage, 1.8, mode="nearest")
    stage[0] = 224
    stage[stage < 0.05] = 0
    channel = np.zeros_like(wet)
    channel[z, x] = True
    dist, near = ndi.distance_transform_edt(~channel, return_indices=True)
    station = np.zeros_like(ground, dtype=np.int32)
    station[z, x] = np.arange(len(path))
    station = station[tuple(near)]
    waterline = stage[station]
    # Only retain satellite water connected to the reconstructed drainage.
    water = ndi.binary_propagation(dist <= 1, mask=(dist <= 1) | wet)
    ocean = water & (ground < 5) & (waterline < 1)
    ocean |= water & (ground < 2) & (dist > 20)
    waterline[ocean] = 0
    radius = ndi.distance_transform_edt(water) * DX
    # The DEM records the water surface. Infer submerged sections, using
    # sounding cells offshore only. Never treat imagery as a depth survey.
    depth = np.minimum(24.0, 0.25 + 0.065 * radius)
    depth = np.where(dist <= 1, np.maximum(depth, 1.15), depth)
    depth = np.where(
        ocean,
        np.minimum(
            43.0,
            np.minimum(
                1.5
                + 0.0019
                * np.maximum(0, length[station] - length[np.argmax(stage == 0)]),
                0.4 + 0.16 * radius,
            ),
        ),
        depth,
    )
    sounds = marine_survey(folder)
    measured = ocean & np.isfinite(sounds) & (length[station] >= length[-1] - 400)
    depth[measured] = sounds[measured]
    bed = np.where(water, waterline - depth, ground)
    depth[~water] = 0
    # Remove photographed water from albedo before GPU shading.
    erase = ndi.binary_dilation(water | (scl == 6), iterations=1)
    fill = ndi.distance_transform_edt(
        erase, return_distances=False, return_indices=True
    )
    rgb[erase] = rgb[fill[0][erase], fill[1][erase]]
    sources = np.zeros_like(ground)

    def feed(point, q):
        sources[tuple(path[nearest(path, point)])] += q

    for distance, q in [(0, 10.08), (50, 0.48), (150, 1.44)]:
        sources[tuple(path[np.argmin(abs(length - distance))])] += q
    feed(CONFLUENCES[0], 1.1)
    feed(CONFLUENCES[2], 8.19)
    feed((15.9775128, 43.8023166), 3.88)
    # Residual catchment inflow is a boundary assumption, not a gauge prediction.
    recharge = (length >= 18800) & (length <= 22000)
    sources[z[recharge], x[recharge]] += (31.47 - 12 - 1.1 - 8.19) / recharge.sum()
    lower = (length > 22000) & (stage > 40)
    sources[z[lower], x[lower]] += (53.1 - 31.47 - 3.88) / lower.sum()
    feed((15.8443261, 43.8256688), 1.14)
    with (folder / "krka.bin").open("wb") as out:
        np.array([1, NX, NZ, DX], dtype="<i4").tofile(out)
        cells = np.zeros((NZ, NX, 4), dtype="<f4")
        cells[:, :, 0] = bed
        cells[:, :, 1] = depth
        cells.tofile(out)
        np.dstack((rgb, np.full_like(scl, 255, dtype="B"))).astype("B").tofile(out)
        np.dstack((sources, ocean)).astype("<f4").tofile(out)
    observed = read(folder / "august.tif", method=Resampling.nearest) == 6
    report = {
        "length_m": length[-1],
        "fresh_m": length[np.argmax(stage == 0)],
        "input_m3_s": float(sources.sum(dtype=float)),
        "water_km2": water.sum() * DX**2 / 1e6,
        "sounding_cells": int(measured.sum()),
        "august_water_iou": float((observed & water).sum() / (observed | water).sum()),
        "falls": {},
    }
    for name, location in FALLS.items():
        j = nearest(path, location)
        report["falls"][name] = {
            "distance_m": length[j],
            "offset_m": np.linalg.norm(path[j] - index(*location)) * DX,
            "local_drop_m": stage[j - 15] - stage[j + 15],
        }
    np.savetxt(
        folder / "profile.csv",
        np.c_[length, x, z, ground[z, x], stage, bed[z, x], sources[z, x]],
        delimiter=",",
        header="distance_m,col,row,dsm_m,stage_m,bed_m,local_input_m3_s",
        comments="",
    )
    print(json.dumps(report, indent=2))
    (folder / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--folder", type=Path, default=Path("build/krka"))
    folder = parser.parse_args().folder
    acquire(folder)
    build(folder)
