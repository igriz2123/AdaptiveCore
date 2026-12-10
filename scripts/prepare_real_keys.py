"""Verify downloaded extracts and generate lossless int32 key samples."""
import argparse
from collections import Counter
import csv
from datetime import datetime, timedelta
from decimal import Decimal
import json
from pathlib import Path
import random
import sqlite3
import struct
import zipfile

from run_optional_study import digest, dump, require


def earthquake_keys(path):
    epoch = datetime.fromisoformat("2024-01-01T00:00:00+00:00")
    end = datetime.fromisoformat("2024-02-18T00:00:00+00:00")
    with path.open(encoding="utf-8", newline="") as stream:
        data = list(csv.DictReader(stream))
    keys = []
    for row in data:
        require(row["net"] == "us" and row["id"].startswith("us"), "Unexpected catalog contributor")
        stamp = datetime.fromisoformat(row["time"])
        if epoch <= stamp < end:
            elapsed = stamp - epoch
            require(elapsed.microseconds % 1000 == 0, "Timestamp needs sub-millisecond resolution")
            keys.append(elapsed // timedelta(milliseconds=1) - 2**31)
    return keys, {"download_rows": len(data), "field": "UTC event time in exact milliseconds",
                  "origin_utc": epoch.isoformat(), "end_exclusive_utc": end.isoformat(), "bias": -2**31}


def longitude_keys(archive, directory):
    with zipfile.ZipFile(archive) as source:
        require(source.testzip() is None, "GeoPackage ZIP CRC mismatch")
        names = [name for name in source.namelist() if name.endswith(".gpkg")]
        require(len(names) == 1 and names[0] == Path(names[0]).name, "Unexpected GeoPackage archive layout")
        path = directory / names[0]
        contents = source.read(names[0])
        if path.exists():
            require(path.read_bytes() == contents, "Existing extracted GeoPackage differs")
        else:
            with path.open("xb") as out:
                out.write(contents)
    keys = []
    with sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True) as db:
        require(db.execute("PRAGMA integrity_check").fetchone() == ("ok",), "GeoPackage SQLite integrity check failed")
        srs, updated = db.execute("SELECT srs_id,last_change FROM gpkg_contents WHERE table_name='gis_osm_natural_free'").fetchone()
        definition, = db.execute("SELECT definition FROM gpkg_spatial_ref_sys WHERE srs_id=?", (srs,)).fetchone()
        require("WGS 84" in definition or "WGS_1984" in definition, "Expected geographic WGS 84 longitude")
        for blob, in db.execute("SELECT geom FROM gis_osm_natural_free"):
            require(blob[:4] == b"GP\x00\x01" and blob[8:13] == b"\x01\x01\x00\x00\x00" and len(blob) == 29,
                    "Expected little-endian GeoPackage point with no envelope")
            longitude, = struct.unpack_from("<d", blob, 13)
            scaled = Decimal(str(longitude)) * 10**7
            require(scaled == scaled.to_integral_value() and float(scaled / 10**7).hex() == longitude.hex(),
                    "Longitude fails exact decimal-grid round trip")
            keys.append(int(scaled))
    return keys, {"source_layer": "gis_osm_natural_free", "field": "WGS 84 longitude × 10^7",
                  "source_last_change": updated, "gpkg_sha256": digest(path), "srs_id": srs}


def characterize(keys):
    counts = Counter(keys)
    ordered = sorted(counts)
    gaps = sorted(b - a for a, b in zip(ordered, ordered[1:]))
    require(len(ordered) >= 2 and -(2**31) <= ordered[0] < ordered[-1] < 2**31,
            "Dataset cannot be represented losslessly as signed int32")
    def quantile(q):
        return gaps[round(q * (len(gaps) - 1))]
    return {"rows": len(keys), "distinct": len(ordered), "duplicate_rows": len(keys) - len(ordered),
            "min": ordered[0], "max": ordered[-1], "span": ordered[-1] - ordered[0],
            "gap_min": gaps[0], "gap_median": quantile(.5), "gap_p95": quantile(.95), "gap_max": gaps[-1],
            "unit_gaps": gaps.count(1), "unit_gap_fraction": gaps.count(1) / len(gaps)}


def cdf(path, distributions):
    colors = {"usgs": "#186a86", "osm": "#d37327", "dense": "#777777"}
    svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="720" height="450" viewBox="0 0 720 450">',
           '<rect width="720" height="450" fill="white"/>',
           '<g font-family="Arial,sans-serif" fill="#263943"><text x="72" y="28" font-size="20">Sampled key distributions</text>',
           '<path d="M 75 55 V 368 H 660" fill="none" stroke="#263943"/>',
           '<text x="322" y="408">Fraction of numeric key span</text>',
           '<text x="12" y="51">CDF</text><text x="57" y="61">1</text><text x="65" y="388">0</text><text x="650" y="388">1</text>']
    for line, (name, keys) in enumerate(distributions.items()):
        color = colors[name]
        span = keys[-1] - keys[0]
        points = " ".join(f"{75 + 585 * (key - keys[0]) / span:.2f},{368 - 313 * i / (len(keys)-1):.2f}"
                          for i, key in enumerate(keys))
        svg.extend((f'<polyline points="{points}" fill="none" stroke="{color}" stroke-width="2"/>',
                    f'<text x="110" y="{76+line*22}" fill="{color}">{name.upper()}</text>'))
    path.write_text("\n".join(svg + ["</g></svg>"]) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--size", type=int, default=768)
    args = parser.parse_args()
    root = args.directory
    inputs = {"usgs": (root / "usgs.csv", earthquake_keys),
              "osm": (root / "liechtenstein.zip", lambda path: longitude_keys(path, root))}
    receipts, distributions = {}, {}
    for name, (path, extract) in inputs.items():
        keys, provenance = extract(path)
        stats = characterize(keys)
        sample = sorted(random.Random(20261209).sample(sorted(set(keys)), args.size))
        output = root / f"{name}.keys"
        with output.open("x", encoding="ascii", newline="\n") as stream:
            stream.writelines(f"{key}\n" for key in sample)
        receipts[name] = dict(provenance, population=stats, sample=characterize(sample), source_bytes=path.stat().st_size,
                              source_sha256=digest(path), key_file=output.as_posix(), key_sha256=digest(output))
        distributions[name] = sample
    distributions["dense"] = list(range(args.size))
    dump(root / "characterization.json", {"seed": 20261209, "selection": "uniform without replacement on sorted distinct keys",
         "datasets": receipts, "dense_reference": characterize(distributions["dense"])})
    cdf(root / "key_cdf.svg", distributions)


if __name__ == "__main__":
    main()
