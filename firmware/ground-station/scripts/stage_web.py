"""Stage the existing static application for PlatformIO's LittleFS targets."""
from pathlib import Path
import shutil

Import("env")  # noqa: F821

if any(target in {"buildfs", "uploadfs"} for target in COMMAND_LINE_TARGETS):
    project = Path(env.subst("$PROJECT_DIR"))
    root = project.parents[1]
    destination = Path(env.subst("$PROJECT_DATA_DIR"))
    if destination.exists():
        shutil.rmtree(destination)
    destination.mkdir(parents=True)
    shutil.copy2(root / "index.html", destination)
    shutil.copytree(
        root / "assets", destination / "assets", ignore=shutil.ignore_patterns("*.map")
    )
    size = sum(path.stat().st_size for path in destination.rglob("*") if path.is_file())
    print(f"Staged {size} bytes of frontend assets for the 1 MiB web partition.")
