# Автозамена встроенного 5x7 шрифта GFX (кириллица / иконки yoRadio).
# Источник: src/fonts/glcdfont.c
# Куда:
#   - Arduino_GFX → .../GFX Library for Arduino/src/font/glcdfont.h
#   - Adafruit_GFX → .../Adafruit GFX Library/glcdfont.c
# Копирует только если содержимое отличается (иначе каждый билд трогал бы timestamp → лишний rebuild).
#
# Подключение:
#   1) extra_scripts = post:tools/patch_glcdfont.py в platformio.ini
#   2) облако / чистый раннер: сначала pio pkg install, затем
#      PIOENV=<env> python3 tools/patch_glcdfont.py
#      Иначе первый pio run может собрать стоковый шрифт (кракозябры на дисплее).

from pathlib import Path
import os
import sys

# extra_scripts даёт Import("env"); отдельный python3 — берём PIOENV из окружения.
_STANDALONE = False
try:
    Import("env")  # pylint: disable=undefined-variable
    PROJECT_DIR = Path(env["PROJECT_DIR"])  # noqa: F821
    PIOENV = env["PIOENV"]  # noqa: F821
    LIBDEPS = Path(env["PROJECT_LIBDEPS_DIR"]) / PIOENV  # noqa: F821
except NameError:
    _STANDALONE = True
    PROJECT_DIR = Path(__file__).resolve().parent.parent
    PIOENV = os.environ.get("PIOENV", "").strip()
    if not PIOENV:
        print("[patch_glcdfont] НЕТ PIOENV — для ручного запуска задайте PIOENV=<env>")
        sys.exit(1)
    LIBDEPS = PROJECT_DIR / ".pio" / "libdeps" / PIOENV

SRC = PROJECT_DIR / "src" / "fonts" / "glcdfont.c"

# (путь назначения, подпись в логе)
TARGETS = (
    (LIBDEPS / "GFX Library for Arduino" / "src" / "font" / "glcdfont.h", "Arduino_GFX"),
    (LIBDEPS / "Adafruit GFX Library" / "glcdfont.c", "Adafruit_GFX"),
)


def _same_bytes(a: Path, b: Path) -> bool:
    try:
        return a.read_bytes() == b.read_bytes()
    except OSError:
        return False


def _fail(msg: str) -> None:
    print(f"[patch_glcdfont] {msg}")
    sys.exit(1)


def patch_glcdfont():
    if not SRC.is_file():
        _fail(f"НЕТ источника: {SRC}")

    src_data = SRC.read_bytes()
    any_missing = False

    for dst, label in TARGETS:
        if not dst.parent.is_dir():
            print(f"[patch_glcdfont] {label}: lib ещё нет ({dst.parent})")
            any_missing = True
            continue
        if dst.is_file() and _same_bytes(SRC, dst):
            print(f"[patch_glcdfont] {label}: уже наш шрифт, ок")
        else:
            dst.write_bytes(src_data)
            print(f"[patch_glcdfont] {label}: заменён → {dst}")
        # После записи файл обязан совпасть с источником — иначе в прошивку уйдёт сток.
        if not _same_bytes(SRC, dst):
            _fail(f"{label}: после записи шрифт не совпал с {SRC}")

    if any_missing:
        if _STANDALONE:
            _fail("библиотеки GFX не скачаны — сначала pio pkg install -e " + PIOENV)
        print(
            "[patch_glcdfont] Часть библиотек ещё не скачана. "
            "После первого pio run (когда появится .pio/libdeps) пересоберите ещё раз."
        )


patch_glcdfont()
