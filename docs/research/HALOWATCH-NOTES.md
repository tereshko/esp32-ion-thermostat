# HaloWatch (github.com/PopaSpinka/HaloWatch) — разбор 2026-12-06

Лицензия: MIT (код Halo). Ассеты с оговорками: глифы Google Sans Flex — OFL 1.1, Font Awesome Free — CC BY 4.0, числа пружин из Compose for Wear OS — Apache 2.0.

Железо у них: Waveshare ESP32-S3-Touch-AMOLED-1.75C, AMOLED 466x466 CO5300 по QSPI 80 МГц, тач CST9217, сигнал TE разведён. LVGL НЕТ — своя библиотека Halo. Драйверы дисплея/тача к нам не переносятся (другие протоколы).

Почему у них DMA работает: дескрипторы GDMA — статические массивы в DRAM, аллокации в рантайме нет; GDMA программируется напрямую (gdma_ll), spi_master только на инициализации, LovyanGFX не используется. Наш краш pushImageDMA — unchecked NULL из _alloc_dmadesc внутри LovyanGFX. Их код — чертёж, если писать свой flush-путь под ST7796.

Потолок нашей шины: кадр 320x480x2 = 307200 байт; SPI 40 МГц 1 линия = 61.4 мс -> ~16 fps максимум на полном кадре. Плавными могут быть только анимации малых областей.

Берём в panel-fw (LVGL):
- Пружины: halo_spring/halo_spring_run (точная матрица шага 2x2, движение не зависит от fps), константы HALO_M3_* из libraries/Halo/src/Halo.h (DEFAULT 0.281/1.0, M3X_* с перелётом, PAGER 0.1405/1.0). Источник кода: libraries/Halo/src/halo_ui.cpp.
- Easing: cubic-bezier таблицей 65 точек (halo_ease_make).
- Списки: fling v *= exp(-3.2*dt), резина halo_rubber (iOS-формула), доводка пружиной.
- Rolling digits: halo_roll.cpp — посимвольно, каскад справа налево, задержка 0.07 с.
- Переходы экранов: числа Android 16 — вход справа с ростом 0.8->1; уход влево, масштаб 0.85, яркость 0.6.
- Дисциплина damage-only: анимировать малые регионы.

Не берём: драйвер CO5300, драйвер CST9217, TE-синхронизацию (на MSP3526 TE не разведён), круглые эффекты, их шрифтовой конвейер — только как идею.
