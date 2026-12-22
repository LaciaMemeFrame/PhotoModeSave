# PhotoModeSave

Фикс кнопки «Сохранить фото» в фоторежиме (Photo Studio) для **larp-more-better**.

Поддерживаемые версии порта: **v0.6.x** и **v0.8.x** (проверено на v0.8.1).

## Установка

1. Скопировать `PhotoModeSave.dll` в `...\larp-more-better\mods\`.
2. Запустить игру как обычно.
3. В `mods\PhotoModeSave.log` должно появиться `patched take_screenshot stub at ...` (на v0.8.x — с пометкой `[v0.8]`).
4. Скриншоты сохраняются в `...\larp-more-better\screenshots\` (или в папку из переменной `LARP_SCREENSHOTS`, если она задана).

## Что нового в 1.1

- Поддержка larp-more-better **v0.8.x**: патчится настоящий `take_screenshot` из `CAPTURE_VTABLE` (слот 0x28), а не чужой HLE-стаб с таким же `0x80070032` (в v0.8.1 под старую сигнатуру попадал `launch_uri`).
- Сохранена поддержка v0.6.x.
- В исходнике и сборке (`PhotoModeSave.cpp`, `build.bat`) — мод по-прежнему только патчит память процесса и сохраняет PNG через GDI+.

## Сборка

Из каталога с исходником (нужны MSVC Build Tools x64 и Windows SDK):

```bat
build.bat
```
