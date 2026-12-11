#!/usr/bin/env python3
"""Cross-tool Parquet interoperability check.

Exercises the CLI converter against pyarrow files and verifies pyarrow can
read pitlane-written Parquet files (schema, metadata, compression, values).
Skips with exit 0 when pyarrow is not installed.
"""
import csv
import os
import subprocess
import sys
import tempfile

try:
    import pyarrow as pa
    import pyarrow.parquet as pq
except Exception as exc:  # pragma: no cover - optional dependency
    print(f"parquet_interop: skipped ({exc})")
    sys.exit(0)


def run(bin_path, *args):
    proc = subprocess.run([bin_path, *args], text=True, capture_output=True)
    if proc.returncode != 0:
        raise AssertionError(f"command failed: {args}\nstdout={proc.stdout}\nstderr={proc.stderr}")
    return proc.stdout


def main():
    if len(sys.argv) != 2:
        print("usage: parquet_interop_check.py PITLANE_TRADING", file=sys.stderr)
        return 2
    bin_path = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix="pitlane_parquet_interop_") as td:
        # 1. CSV -> Parquet, then inspect with pyarrow.
        src_csv = os.path.join(td, "quotes.csv")
        with open(src_csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["# pitlane tape v2 exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase"])
            for i in range(64):
                w.writerow([1700000000000000 + i * 1000, 1, 10000 + i, 10020 + i,
                            10010 + i, 100 + i, 200 + i, i % 7, i % 4])
        pq1 = os.path.join(td, "quotes.parquet")
        run(bin_path, "--convert", src_csv, "--out", pq1)
        table = pq.read_table(pq1)
        assert table.num_rows == 64, table.num_rows
        assert table.schema.names == [
            "exch_us", "local_us", "name", "bid_px", "ask_px", "last_px",
            "bid_qty", "ask_qty", "last_qty", "phase"], table.schema.names
        assert str(table.schema.field("exch_us").type) == "int64"
        assert str(table.schema.field("name").type) == "uint32"
        assert str(table.schema.field("phase").type) == "uint8"
        md = {k.decode(): v.decode() for k, v in (table.schema.metadata or {}).items()}
        assert md.get("pitlane.format") == "quote", md
        assert md.get("pitlane.time_unit") == "us", md
        assert md.get("pitlane.price_scale") == "10000", md
        assert md.get("pitlane.schema_version") == "2", md
        d = table.to_pydict()
        assert d["exch_us"][10] == 1700000000000000 + 10000
        assert d["bid_px"][10] == 10010
        comp = pq.ParquetFile(pq1).metadata.row_group(0).column(0).compression
        assert comp == "SNAPPY", comp

        # 2. External pyarrow file using common aliases, nanosecond timestamps,
        #    float prices and no pitlane metadata -> CSV and block conversion.
        ext = os.path.join(td, "external.parquet")
        rows = 32
        tbl = pa.table({
            "ts_event": pa.array([1700000000000000000 + i * 1000000 for i in range(rows)], type=pa.int64()),
            "ts_init": pa.array([1700000000000000005 + i * 1000000 for i in range(rows)], type=pa.int64()),
            "name": pa.array([7] * rows, type=pa.uint32()),
            "bid_px": pa.array([100.0 + i * 0.01 for i in range(rows)], type=pa.float64()),
            "ask_px": pa.array([100.02 + i * 0.01 for i in range(rows)], type=pa.float64()),
            "last_px": pa.array([100.01 + i * 0.01 for i in range(rows)], type=pa.float64()),
            "bid_qty": pa.array([10 + i for i in range(rows)], type=pa.int64()),
            "ask_qty": pa.array([20 + i for i in range(rows)], type=pa.int64()),
            "last_qty": pa.array([i % 3 for i in range(rows)], type=pa.int64()),
            "phase": pa.array([0] * rows, type=pa.uint8()),
        })
        pq.write_table(tbl, ext, compression="snappy")
        out_csv = os.path.join(td, "external.csv")
        run(bin_path, "--convert", ext, "--out", out_csv)
        with open(out_csv) as f:
            lines = [ln.strip() for ln in f if ln.strip() and not ln.startswith("#")]
        assert len(lines) == rows, len(lines)
        vals = lines[3].split(",")
        assert int(vals[0]) == 1700000000003000, vals[0]  # ns -> us
        assert int(vals[1]) == 7, vals[1]
        assert int(vals[2]) == 1000300, vals[2]  # 100.03 * 10000
        assert int(vals[3]) == 1000500, vals[3]
        assert int(vals[4]) == 1000400, vals[4]
        assert int(vals[5]) == 13 and int(vals[8]) == 0, vals

        out_plt = os.path.join(td, "external.plt")
        out_pq = os.path.join(td, "external_round.parquet")
        run(bin_path, "--convert", ext, "--out", out_plt)
        run(bin_path, "--convert", out_plt, "--out", out_pq)
        t2 = pq.read_table(out_pq)
        assert t2.num_rows == rows
        assert t2.to_pydict()["bid_px"][3] == 1000300
        assert t2.to_pydict()["exch_us"][3] == 1700000000003000

        # 3. External event Parquet -> MBO -> canonical Parquet, then pyarrow.
        ext_ev = os.path.join(td, "external_event.parquet")
        ev = pa.table({
            "exch_us": pa.array([1700000001000000 + i * 100 for i in range(8)], type=pa.int64()),
            "local_us": pa.array([1700000001000001 + i * 100 for i in range(8)], type=pa.int64()),
            "seq": pa.array([100 + i for i in range(8)], type=pa.uint64()),
            "id": pa.array([200 + i for i in range(8)], type=pa.uint64()),
            "px": pa.array([50.0 + i * 0.01 for i in range(8)], type=pa.float64()),
            "qty": pa.array([1 + i for i in range(8)], type=pa.int64()),
            "aux": pa.array([i for i in range(8)], type=pa.int64()),
            "aux2": pa.array([0] * 8, type=pa.int64()),
            "aux3": pa.array([0] * 8, type=pa.int64()),
            "aux4": pa.array([0] * 8, type=pa.int64()),
            "name": pa.array([3] * 8, type=pa.uint32()),
            "kind": pa.array([1, 1, 1, 2, 5, 3, 1, 1], type=pa.uint8()),
            "last": pa.array([0, 0, 0, 0, 0, 0, 0, 1], type=pa.uint8()),
            "side": pa.array([0, 1, 1, 1, 0, 0, 2, 2], type=pa.uint8()),
            "act": pa.array([0, 1, 2, 0, 0, 0, 3, 0], type=pa.uint8()),
        })
        pq.write_table(ev, ext_ev)
        out_mbo = os.path.join(td, "events.mbo")
        out_ev = os.path.join(td, "events.parquet")
        run(bin_path, "--convert", ext_ev, "--out", out_mbo)
        run(bin_path, "--convert", out_mbo, "--out", out_ev)
        te = pq.read_table(out_ev)
        assert te.num_rows == 8
        emd = {k.decode(): v.decode() for k, v in (te.schema.metadata or {}).items()}
        assert emd.get("pitlane.format") == "event", emd
        assert emd.get("pitlane.schema_version") == "1", emd
        ed = te.to_pydict()
        assert ed["px"][5] == 500500, ed["px"]
        assert ed["seq"][7] == 107 and ed["id"][7] == 207
        assert ed["kind"][4] == 5 and ed["last"][7] == 1 and ed["act"][6] == 3

    print("parquet_interop: ok")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print(f"parquet_interop: FAIL {exc}", file=sys.stderr)
        sys.exit(1)
