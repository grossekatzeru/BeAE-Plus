# drivers

Исходники драйверов Haiku, которые правятся в рамках проекта.

- `usb_audio/` - драйвер USB Audio Class (src/add-ons/kernel/drivers/audio/usb).
  Первый коммит - исходники без изменений, дальше правки отдельными коммитами. Описание изменений: `usb_audio/README.md`.
- `hda/` - петля «Loopback mute» для драйвера hda (вместе со вторым стереовходом, `hda-2adc`); описание: `hda/README.md`.
- Патчи для драйвера hda (два АЦП) и add-on multi_audio лежат в `docs/hda-two-inputs/`, патчи multi_audio для USB - в `usb_audio/`.
- **`HAIKU-DEVELOPERS.md`** (русская версия: `HAIKU-DEVELOPERS.ru.md`) - сводка для разработчиков Haiku (английский): что найдено и исправлено в usb_audio, multi_audio и hda, какие патчи проверены, а какие нет.

Не собирается вместе с BeAE: файлы кладутся в дерево Haiku
(`src/add-ons/kernel/drivers/audio/usb`), сборка `jam -q usb_audio`.
