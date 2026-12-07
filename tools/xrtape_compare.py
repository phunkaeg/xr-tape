"""Compare upstream stereo image pairs written by xr-tape."""

import argparse
import json
from pathlib import Path


def read_ppm(path):
    with path.open("rb") as image:
        if image.readline(8) != b"P6\n":
            raise ValueError("expected P6 image")
        width, height = map(int, image.readline(64).split())
        if min(width, height) < 1 or width * height > 128 * 1024 * 1024 // 4:
            raise ValueError("invalid image dimensions")
        if image.readline(8) != b"255\n":
            raise ValueError("expected 8-bit RGB")
        pixels = image.read(width * height * 3 + 1)
        if len(pixels) != width * height * 3:
            raise ValueError("incomplete or oversized image")
        return (width, height), pixels


def linear_table(srgb):
    def decode(n):
        v = n / 255
        if not srgb:
            return v
        return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
    return [decode(i) for i in range(256)]


def compare(trace):
    pairs = {}
    with trace.open(encoding="utf-8") as stream:
        for line in stream:
            row = json.loads(line)
            if row.get("r") == "image" and row.get("source") == "submitted":
                pairs.setdefault((row["frame"], row["layer"]), []).append(row)
    for (frame, layer), rows in pairs.items():
        output = {"frame": frame, "layer": layer}
        try:
            if len(rows) != 2 or {row["eye"] for row in rows} != {0, 1}:
                raise ValueError("incomplete or duplicate image records")
            if any(row["status"] != "ok" for row in rows):
                raise ValueError(", ".join(row["status"] for row in rows))
            rows.sort(key=lambda row: row["eye"])
            decoded = []
            for row in rows:
                name = row["file"]
                if not name or name != Path(name).name or any(c in name for c in "/\\:"):
                    raise ValueError("invalid artifact filename")
                size, data = read_ppm(trace.parent / name)
                if tuple(row["sub"]["rect"][2:]) != size:
                    raise ValueError("artifact dimensions differ from submitted rectangle")
                decoded.append((size, data, linear_table(row["srgb"])))
            (ls, left, lt), (rs, right, rt) = decoded
            if ls != rs:
                raise ValueError("eye rectangles differ in size")
            if rows[0]["srgb"] == rows[1]["srgb"] and left == right:
                output.update(status="IDENTICAL", mean_abs_linear=0.0, changed_fraction=0.0)
            else:
                delta, changed = 0.0, 0
                for i in range(0, len(left), 3):
                    diff = sum(abs(lt[left[j]] - rt[right[j]]) for j in range(i, i + 3))
                    delta += diff
                    changed += diff > 0
                output.update(status="DIFFERENT" if changed else "IDENTICAL",
                              mean_abs_linear=delta / len(left),
                              changed_fraction=changed * 3 / len(left))
        except (KeyError, OSError, ValueError) as error:
            output.update(status="SKIP", reason=str(error))
        yield output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--require-distinct", action="store_true",
                        help="fail if any pair is identical or lacks comparable pixels")
    args = parser.parse_args()
    try:
        results = list(compare(args.trace))
    except (KeyError, OSError, ValueError) as error:
        parser.exit(2, f"Could not read trace: {error}\n")
    if not results:
        results.append({"status": "SKIP", "reason": "no submitted image pairs"})
    for result in results:
        print(json.dumps(result))
    return int(args.require_distinct and any(r["status"] != "DIFFERENT" for r in results))


if __name__ == "__main__":
    raise SystemExit(main())
