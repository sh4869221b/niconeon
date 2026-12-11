"""Summarize startup probe JSON lines and compare matched admissions."""

import argparse
import collections
import json
import statistics


def read_rows(label, paths):
    for path in paths:
        with open(path, encoding="utf-8") as stream:
            for line in stream:
                if line.startswith("{"):
                    row = json.loads(line)
                    if row["trial"] >= 0:
                        yield label, row


def admission_identity(row):
    return tuple(
        (entry["id"], entry["at_ms"], entry["admit_media_ms"])
        for entry in row["id_times"]
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pr110", nargs="+", required=True)
    parser.add_argument("--bd00", nargs="+", required=True)
    parser.add_argument("--proof", nargs="+", required=True)
    options = parser.parse_args()
    groups = collections.defaultdict(list)
    fixture_identities = {}
    matched_pixels = {}

    for label, paths in vars(options).items():
        for label, row in read_rows(label, paths):
            if not row["exact"]:
                raise ValueError(f"{label}/{row['fixture']}: invalid run")
            name = row["fixture"]
            identity = admission_identity(row)
            if fixture_identities.setdefault(name, identity) != identity:
                raise ValueError(f"{label}/{name}: changed IDs or admission media time")
            if not row["still_missing_ids"] and row["admit_ids"]:
                digest = row["image_bytes_by_id_sha256"]
                if matched_pixels.setdefault(name, digest) != digest:
                    raise ValueError(f"{label}/{name}: image-byte digests do not match")
            groups[(label, name, row["arm"])].append(row)

    for (label, name, arm), samples in sorted(groups.items()):
        def sequence(key):
            return [row[key] for row in samples]

        def median(key):
            return statistics.median(sequence(key))

        print(json.dumps(dict(
            implementation=label, fixture=name, arm=arm, trials=len(samples),
            first_cpu=sequence("first_cpu_ids"),
            ready_at_first_viewport_intersection=sequence("cpu_ready_at_first_viewport_intersection_ids"),
            missing_at_end=[len(row["still_missing_ids"]) for row in samples],
            bitmap_bytes_median=median("worker_image_bytes"),
            images_painted_median=median("images_painted_before_admission_or_late"),
            gate_us=sequence("extra_start_delay_us"),
            receipt_p95_us_median=median("cpu_delay_p95_us"),
            receipt_p99_us_median=median("cpu_delay_p99_us"),
            loop_p95_us_median=median("tick_work_p95_us"),
            loop_p99_us_median=median("tick_work_p99_us"),
        )))


if __name__ == "__main__":
    main()
