# hda - Loopback mute controls (BeAE-Plus patch)

Patch for the Haiku `hda` (Intel High Definition Audio) kernel driver. It adds
mute controls **"Loopback mute"** for the inputs of the output mixers that come
from the *input mixer* (line in / mic / CD ... of the codec, e.g. widget 11 on
Realtek). With them an analog input can be heard directly on the headphones /
speakers in hardware (zero software latency), the way "Listen to this device"
works in Windows.

**NOT compiled and NOT tested on Haiku.** Written against the driver sources
the user supplied (`hda_multi_audio.cpp`); only a patch dry-run was done.

## Files

Важно: этот патч делался поверх **исходного** hda. Если нужны и второй стереовход
(`../../docs/hda-two-inputs/hda-2adc.patch`), и петля, патчи применяются по порядку, а готовый
`hda_multi_audio.cpp` здесь содержит **оба**. Файл без патча 2adc убрал бы второй вход
(у узла стал бы один выход, ошибка «нет свободного выхода» у дорожки «2: ...»).

- `hda-2adc-and-loopback.patch` - оба изменения сразу, к исходному дереву hda
  (из каталога `src/add-ons/kernel/drivers/audio/`: `patch -p1 < hda-2adc-and-loopback.patch`).
- `hda-loopback.patch` - только петля, для дерева, где `hda-2adc.patch` уже применён.
- `hda_multi_audio.cpp` - файл с обоими изменениями (по сравнению с исходным отличаются и
  остальные файлы: `driver.h`, `hda_codec.cpp`, `hda_controller.cpp` нужно брать из патча 2adc).

## What changes

New function `hda_create_loopback_controls()`, called from
`hda_create_control_for_complex()`. For every output-path mixer widget that has
a mute-capable input amplifier it looks at all inputs except the active one
(the DAC); if the input is another mixer (the input mixer), one control
"Loopback mute" (checkbox, **checked = muted**) is created in the group of that
output (e.g. the headphone pin). Nothing else in the driver is changed, so
after start-up everything is muted as before - loopback is off by default.
At most `MULTI_MAX_CONTROLS` (128) controls exist; if there is no room, the
loopback control is skipped and a message is logged.

## Build and install

1. Apply the patch(es) as above (or compare your tree with them), build the driver as before:
   `touch` the changed files, then `jam -q hda`.
2. Copy the result to `~/config/non-packaged/add-ons/kernel/drivers/dev/audio/hmulti/hda`
   (keep a backup of the working one).
3. `/bin/media_server` restart: `hey media_server quit` (or reboot).

## Use

Preferences -> Media -> Audio mixer / *HD Audio* -> Output tab: under the
headphone (and speaker) output there is a new **Loopback mute** checkbox.
Uncheck it, and make sure that the line-in / mic inputs in the input mixer part
are unmuted and have some gain. The signal of the analog input is then mixed
into that output. Watch out for acoustic feedback with a microphone and
speakers: use headphones.

If nothing is heard, send the output of `listdev` / syslog with
`TRACE_MULTI_AUDIO` enabled (the traces print "loopback mute" with the node
numbers).
