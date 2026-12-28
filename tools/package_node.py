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
4. Для ESP32-S3 N16R8 проверьте конфигурацию: esphome config thermostat-s3.yaml
   Для прежнего ESP32 используйте thermostat.yaml.
5. Соберите для S3: esphome compile thermostat-s3.yaml
6. Первый раз прошейте S3 по USB: esphome run thermostat-s3.yaml --device COMx
   Замените COMx на порт новой платы. Отключите старый узел от шины до
   подключения нового. На стене выберите Touch-N-Go Manual.
7. В Home Assistant проверьте Nursery Target (72), Nursery Room Heat On
   (71.4), Nursery Room Heat Off (71.6), Ion Heat On (76), Ion Heat Off (68),
   Ion Cool Off (73), Ion Cool On (81).
   Пороги комнаты определяют моменты запуска/остановки; уставки Ion
   определяют байты стены. Пары по умолчанию: 76/81 при нагреве, 68/73
   при остановке, 68/71 при охлаждении. Wall Manual Heat/Cool показывают
   фактические байты стены. Учитывайте показания датчика самого Ion.
8. Для расписания используйте home-assistant.yaml как пакет HA,
   сверив entity_id с фактическими именами. Проверьте версию node-fw build {build}.
9. Обновите дашборд под пять новых/сохранённых настроек. Прежние относительные
   On/Off Offset больше не применяются; проверьте восстановленные значения.
"""
    target.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(target, "w", compression=ZIP_DEFLATED) as archive:
        for name in ("thermostat.yaml", "thermostat-s3.yaml", "home-assistant.yaml", "secrets.yaml.example"):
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
