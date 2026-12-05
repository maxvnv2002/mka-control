"""Skip the Arduino OTA seed image for this station's factory-only layout."""

import csv
from pathlib import Path

Import("env")  # noqa: F821

partition_csv = Path(env.subst("$PROJECT_DIR")) / env.GetProjectOption("board_build.partitions")
with partition_csv.open(encoding="utf-8") as file:
    layout = [
        tuple(field.strip() for field in row[:3])
        for row in csv.reader(line for line in file if not line.lstrip().startswith("#"))
        if len(row) >= 3
    ]

if ("factory", "app", "factory") in layout and not any(
    kind == "data" and subtype == "ota" for _, kind, subtype in layout
):
    flags = list(env.get("UPLOADERFLAGS", []))
    for index in range(len(flags) - 1):
        if flags[index] == "0xe000" and Path(str(flags[index + 1])).name == "boot_app0.bin":
            # 0xe000 starts inside NVS. A factory-only boot has no OTA data to initialize.
            env.Replace(UPLOADERFLAGS=flags[:index] + flags[index + 2:])
            break
