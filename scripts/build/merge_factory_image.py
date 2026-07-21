#!/usr/bin/env python3
"""Add a deterministic merged ESP32 factory-image target to PlatformIO."""

from __future__ import annotations

from pathlib import Path
import subprocess


def register_platformio_target() -> None:
    Import("env")  # type: ignore[name-defined]  # noqa: F821

    def merge_factory_image(target, source, env) -> None:
        output = Path(str(target[0])).resolve()
        firmware = Path(str(source[0])).resolve()
        esptool = Path(env.PioPlatform().get_package_dir("tool-esptoolpy")) / "esptool.py"
        command = [
            env.subst("$PYTHONEXE"),
            str(esptool),
            "--chip",
            env.BoardConfig().get("build.mcu", "esp32"),
            "merge_bin",
            "--output",
            str(output),
            "--flash_mode",
            "dio",
            "--flash_freq",
            "40m",
            "--flash_size",
            "4MB",
        ]
        for offset, image in env.get("FLASH_EXTRA_IMAGES", []):
            image_path = Path(env.subst(str(image))).resolve()
            command.extend([str(offset), str(image_path)])
        command.extend([env.subst("$ESP32_APP_OFFSET"), str(firmware)])
        output.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(command, check=True)

    output = env.File(  # type: ignore[name-defined]  # noqa: F821
        "$BUILD_DIR/chain-watcher-esp32dev-headless.factory.bin"
    )
    firmware = env.File("$BUILD_DIR/${PROGNAME}.bin")  # type: ignore[name-defined]  # noqa: F821
    extra_images = [
        env.File(env.subst(str(image)))  # type: ignore[name-defined]  # noqa: F821
        for _, image in env.get("FLASH_EXTRA_IMAGES", [])  # type: ignore[name-defined]  # noqa: F821
    ]
    merged = env.Command(  # type: ignore[name-defined]  # noqa: F821
        output,
        [firmware, *extra_images],
        merge_factory_image,
    )
    env.Alias("mergebin", merged)  # type: ignore[name-defined]  # noqa: F821


try:
    register_platformio_target()
except NameError:
    # This script is a PlatformIO/SCons extension, not a standalone command.
    pass
