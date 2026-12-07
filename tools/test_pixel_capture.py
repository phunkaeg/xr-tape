"""Run the XR-SIM D3D11 probe through the real XR-TAPE layer DLL."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from xrtape_compare import compare, read_ppm
from xrtape_check import Trace, run_checks


def test_mode(probe, runtime, layer, mode, capture):
    with tempfile.TemporaryDirectory(prefix="xr-tape-test-") as tmp:
        directory = Path(tmp)
        env = dict(os.environ, XRSIM_DIR=tmp, XRTAPE_DIR=tmp,
                   XRTAPE_CAPTURE_FRAMES=str(capture), XRTAPE_MAX_FRAMES="100")
        env.pop("XRSIM_HEADSET_CONFIG", None)
        subprocess.run([str(probe), str(runtime), "d3d11", str(layer), mode],
                       env=env, check=True, timeout=45)
        traces = list(directory.glob("*.ndjson"))
        assert len(traces) == 1, traces
        with traces[0].open(encoding="utf-8") as stream:
            rows = [json.loads(line) for line in stream]
        trace = Trace(traces[0])
        attempts = [row for row in rows if row["r"] == "end"]
        assert len(trace.rendered_frames) == sum(row["result"] == 0 for row in attempts)
        assert not trace.duplicate_calls, trace.duplicate_calls
        checks = {result.name: result.status for result in run_checks(trace)}
        assert checks["frame_contract"] == "FAIL", checks  # Intentional invalid submissions.
        assert checks["submitted_pose_matches_located"] == "PASS", checks
        assert checks["eye_pair_shares_display_time"] == "PASS", checks
        first_projection = next(row for row in attempts if row["result"] == 0)
        end_position = rows.index(first_projection)
        waits = [row for row in rows[:end_position] if row["r"] == "wait"]
        assert waits[-1]["seq"] > first_projection["seq"], (waits, first_projection)
        assert waits[-2]["displayTime"] == first_projection["displayTime"]
        with (directory / "capture" / "pipelined-frame.json").open(encoding="utf-8") as stream:
            shot = json.load(stream)
        assert shot["displayTimeNs"] == first_projection["displayTime"], shot
        assert shot["head"]["pos"][0] == 0, shot["head"]
        quads = [layer for row in rows if row["r"] == "end" and row["result"] == 0
                 for layer in row["layers"] if layer["type"] == "quad"]
        assert quads, "quad record missing"
        for quad in quads:
            assert quad["structType"] == 36 and quad["flags"] == 2, quad
            assert quad["space"] and quad["eyeVisibility"] == 2, quad
            assert quad["pose"] == {"p": [0, 0, -2], "o": [0, 0, 0, 1]}, quad
            assert quad["size"] == [0.5, 0.25], quad
            assert quad["sub"]["arrayIndex"] == 1 and quad["sub"]["rect"] == [3, 5, 31, 29], quad
        depths = [view["depth"] for row in rows if row["r"] == "end" and row["result"] == 0
                  for layer in row["layers"] if layer["type"] == "projection"
                  for view in layer["views"] if "depth" in view]
        assert len(depths) == 4 and all(d["farZ"] == "inf" for d in depths), depths
        images = [row for row in rows if row["r"] == "image"]
        assert len(images) == capture * 2, images
        assert len(list(directory.glob("*.ppm"))) == capture * 2
        for image in images:
            assert image["status"] == "ok", image
            assert image["sub"]["arrayIndex"] == image["eye"], image
            assert image["sub"]["rect"] == [3, 5, 31, 29], image
            size, data = read_ppm(directory / image["file"])
            color = b"\x00\x00\xff" if mode == "distinct" and image["eye"] == 1 else b"\xff\x00\x00"
            assert size == (31, 29) and data == color * (31 * 29), image
        results = list(compare(traces[0]))
        assert len(results) == capture, results
        for result in results:
            assert result["status"] == ("IDENTICAL" if mode == "mono" else "DIFFERENT"), result
            expected = 0 if mode == "mono" else 1
            assert result["changed_fraction"] == expected, result
            assert abs(result["mean_abs_linear"] - expected * 2 / 3) < 1e-9, result
        verdict = subprocess.run(
            [sys.executable, "-B", str(Path(__file__).with_name("xrtape_compare.py")),
             str(traces[0]), "--require-distinct"], timeout=20,
            capture_output=True, text=True)
        assert verdict.returncode == (0 if mode == "distinct" and capture else 1), verdict
        print(f"PASS: {mode}, capture={capture}, quads={len(quads)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("runtime", type=Path)
    parser.add_argument("layer", type=Path)
    args = parser.parse_args()
    paths = [path.resolve(strict=True) for path in (args.probe, args.runtime, args.layer)]
    test_mode(*paths, "distinct", 0)
    test_mode(*paths, "mono", 1)
    test_mode(*paths, "distinct", 2)


if __name__ == "__main__":
    main()
