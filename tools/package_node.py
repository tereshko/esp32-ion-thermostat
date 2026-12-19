#!/usr/bin/env python3
"""Build a source-only node flash kit, with current YAML MAC line references."""
import argparse
from pathlib import Path
import re
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
FIRMWARE = ROOT / "firmware"


def make_package(target):
    yaml = (FIRMWARE / "thermostat.yaml").read_text(encoding="utf-8")
    mac_lines = {
        address: index
        for index, line in enumerate(yaml.splitlines(), 1)
        for address in re.findall(r'AA:BB:CC:00:00:0[12]', line)
    }
    if len(mac_lines) != 2:
        raise ValueError("Expected two BLE MAC placeholders")
    core = (FIRMWARE / "components/infinitesp/infinitesp_core.h").read_text(encoding="utf-8")
    build = re.search(r"kNodeFwVersion\s*=\s*(\d+)", core).group(1)
    guide = f"""ТЕРМОСТАТ — build {build}
ESPHome 2026.10.0

1. Распакуйте архив в отдельную папку.
2. Скопируйте secrets.yaml.example в secrets.yaml и укажите Wi-Fi.
3. В thermostat.yaml замените MAC-заглушки BLE:
   строка {mac_lines['AA:BB:CC:00:00:01']} — датчик детской (Room 1).
   строка {mac_lines['AA:BB:CC:00:00:02']} — второй датчик (Room 2).
4. Проверьте конфигурацию: esphome config thermostat.yaml
5. Соберите: esphome compile thermostat.yaml
6. Для установки на проверяемый узел используйте ESPHome OTA или USB
   по процедуре firmware/README.md репозитория. На стене выберите Touch-N-Go Manual.
7. В Home Assistant проверьте сущности Nursery Target °F,
   Nursery Heat On °F и Nursery Heat Off °F.
   Цель по умолчанию 72, включение тепла 71.4, выключение 71.8.
   Отступ остановки D = 4 зашит в прошивку, отдельного числа
   больше нет, как и сдвигов on/off. H/C — ПАРА ВЫЗОВА закона:
   «Тепло вручную» / «Холод вручную» (по умолчанию 75 / 79,
   гард: холод минимум на 3 выше тепла). Ручная правка строки
   стены усваивается узлом в H/C, а не перетирается.
   Реальные байты стены видны в Wall Manual Heat/Cool Setpoint.
8. Для расписания используйте home-assistant.yaml как пакет HA,
   сверив entity_id с фактическими именами. Проверьте версию node-fw build {build}.
9. ВАЖНО после прошивки: восстановленные H/C — старые значения
   (68 / 76), а не 75 / 79. Выставьте «Тепло вручную» = 75
   в HA, иначе пара вызова останется 68 / 76 и тепло не пойдёт.
"""
    target.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(target, "w", compression=ZIP_DEFLATED) as archive:
        for name in ("thermostat.yaml", "home-assistant.yaml", "secrets.yaml.example"):
            archive.write(FIRMWARE / name, name)
        for path in sorted((FIRMWARE / "components").rglob("*")):
            relative = path.relative_to(FIRMWARE)
            if (path.is_file() and "__pycache__" not in relative.parts
                    and not any(part.startswith(".") for part in relative.parts)
                    and path.suffix not in (".pyc", ".pyo")):
                archive.write(path, relative.as_posix())
        archive.writestr("КАК-ПРОШИТЬ.txt", guide)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    make_package(parser.parse_args().output)
