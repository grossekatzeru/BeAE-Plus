# Haiku audio drivers: fixes and findings from the BeAE-Plus project

(Russian version: `HAIKU-DEVELOPERS.ru.md`.)

This document is for Haiku developers. It summarises what was found and
changed in the `usb_audio` and `hda` kernel drivers and in the `multi_audio`
media add-on while making multi-track recording and monitoring work in
[BeAE-Plus](https://github.com/grossekatzeru/BeAE-Plus) (a fork of
HaikuArchives/BeAE). Every change is a patch or a separate git commit, so it
can be reviewed and submitted separately. Nothing here was sent to Haiku yet.

## Test setup

- Haiku built from source (x86_64); version: `<fill in: output of uname -v>`.
- Board: ASRock, Intel 200 Series PCH HD Audio (8086:a2f0), Realtek ALC1220
  (10ec:1220, subsystem 1849:1220).
- USB: Logitech USB Headset (Logitech 960, UAC1) and a generic "USB Audio
  Device" (UAC1), connected to USB 3.x ports.
- The code was written without a Haiku machine at hand: it was built and
  tested by the project owner on his computer, in the cycle "patch -> build
  -> test -> log". Where a change was **not** confirmed by a test it is
  marked so below. Please treat all of it as proposals to review, not as
  finished upstream-quality patches.
- Licence: the driver files keep their original MIT headers (usb_audio:
  Copyright 2009-13 S.Zharski; hda: Haiku, Intel/Realtek parts as in the
  tree). The patches are offered under the same MIT licence.

## Summary table

| # | Component | Problem | Fix | Where | Tested on Haiku |
|---|-----------|---------|-----|-------|-----------------|
| 1 | usb_audio | rate never initialised, no buffers | pick 48000/44100/highest in `Stream::Init()` | `usb_audio/` | yes |
| 2 | usb_audio | recording: packets of different length treated as contiguous (clicks) | raw packet area, copy only `actual_length` | `usb_audio/` | yes |
| 3 | usb_audio | playback: `floor(rate/1000)` frames per packet, device fed too slowly | spread frames over packets, whole 1/rate periods | `usb_audio/` | yes |
| 4 | usb_audio | `GetBuffers()` copied uninitialised kernel stack to user space for a second stream | fix loop/offset, zero array | `usb_audio/` | not hit by the hardware used |
| 5 | usb_audio | device lookup in `open()` wrong after unplug | look up by number in the published name | `usb_audio/` | yes |
| 6 | usb_audio | `B_MULTI_BUFFER_EXCHANGE` returned `B_ERROR` (stale `fBuffersReadySem`) | drain semaphore on open, reset counter on start | `usb_audio/` | yes |
| 7 | usb_audio | playback silent after media_server restart | reselect alternate at every `Start()`, idle alternate on release | `usb_audio/` | yes |
| 8 | usb_audio | playback buffer queue order 0,1,1,0 (clicks) | requeue the completed buffer, report next as `playback_buffer_cycle` | `usb_audio/` | yes |
| 9 | usb_audio | silence at the top of the volume slider (device reports current > max) | clamp volume to the range read from the device | `usb_audio/` | yes |
| 10 | usb_audio | up to 2 channels only; 16 listed channels | up to 32 channels with a shared 32-bit mask budget | `usb_audio/` | no (no multichannel device) |
| 11 | usb_audio | all devices named "USB Audio" | product string as `friendly_name` | `usb_audio/` | yes |
| 12 | multi_audio | recording from a USB node stays at 0:00 (node never started) | `TimeSourceOp(B_TIMESOURCE_START)` queues `B_START` | `usb_audio/multi_audio-start.patch` | recording works with it |
| 13 | multi_audio | buffer size of each output computed from all input channels (pulsating sound with two stereo outputs) | size per output channel count | `docs/hda-two-inputs/multi_audio-buffer.patch` | **no** |
| 14 | hda | only one ADC is recorded | two converters in one 4-channel stream | `docs/hda-two-inputs/hda-2adc.patch` | yes (author's board) |
| 15 | hda | analog line-in/mic can not be heard on the output in hardware | "Loopback mute" controls for output-mixer inputs from the input mixer | `hda/hda-loopback.patch` | yes (author's board) |

Details follow. Longer write-ups with build steps are in
`usb_audio/README.md`, `hda/README.md` and `docs/hda-two-inputs/README.md`.

## usb_audio (`drivers/usb_audio`)

The first commit of the directory (`b8950fc`) is the unmodified Haiku source;
`git diff b8950fc -- drivers/usb_audio` shows all changes. The commit messages
explain each item.

Findings worth knowing even if the patches are not taken as they are:

- **multi_audio buffer convention.** The `multi_audio` add-on and `hda` use
  `playback_buffer_cycle` = the buffer that is playing now; the add-on fills
  `cycle - 1`. A driver that reports the buffer it just *completed* leaves the
  application filling the buffer that is queued next, and the result is
  silence or repeated buffers. `record_buffer_cycle` is used directly.
- **Playback queue.** `Start()` queues both buffers; the old completion
  callback then advanced the index and queued again, so the order was
  0,1,1,0,1,0. The fix requeues the buffer that was just played (strict
  0,1,0,1). (Commits `293a338`, `d86cb0d`.)
- **Isochronous recording.** Packets have 44 or 45 frames at 44.1 kHz; the
  driver must copy `actual_length` bytes of each packet, not a fixed size.
  Packets with data are used whatever their status (short packets may carry a
  non-OK status).
- **Volume range.** UAC1 volumes are 1/256 dB. The Logitech 960 reports a
  current volume of +0.058 dB with a maximum of -0.003 dB; writing the
  "current" value back silenced the device. The driver now keeps values
  inside the range read from the device (one step below the maximum if
  possible). (Commit `b509173`.)
- **Alternate setting.** Selecting the alternate only once at configuration
  time left the stream silent after the media server had closed and reopened
  the device (the transfers looked correct in the log). The fix selects the
  alternate in `Start()` and goes back to the zero-bandwidth alternate when
  the buffers are released.
- **Kernel/user addresses.** The application buffer area must be created in
  the ioctl context (the team of the application), not at device init, or the
  application is handed kernel addresses.
- **`GetBuffers()` leak.** For a second stream of the same direction the
  channel loop `for (c = startChannel; c < fNumChannels; ...)` did not run
  and an uninitialised kernel stack array was copied to user space.
- **Diagnostics.** `usb_audio.settings` (`trace 0x7F`, `logfile ...`) logs the
  selected alternate, packet sizes, packet statuses and the first buffer
  exchanges. A trace to the log file slows the driver and can cause
  occasional stutter; switch it off for normal use.
- `tools/usb_record_test` (in the BeAE-Plus repository) is a small
  command-line program that opens the device through the multi_audio ioctls
  and records/plays a tone; it found the stale-semaphore bug.

Known and **not** fixed: USB Audio Class 2.0 devices are rejected
(`bcdADC != 0x0100`); no explicit feedback endpoint for asynchronous
playback; 125 µs microframes are not used; 24 bit in 3-byte subframes
(Haiku ticket #20267); at most 32 reported channels in total.

An observation outside the driver: unplugging a USB device while a stream is
running ends in the kernel debugger on the project owner's system; the owner
considers it expected for his setup and it is not investigated further here.

## multi_audio add-on

Two patches, both for `src/add-ons/media/media-add-ons/multi_audio`
(`patch -p2` for the first, `patch -p1` for the second, see the READMEs).

1. `usb_audio/multi_audio-start.patch` - `BMediaRecorder::Start()` calls
   `StartTimeSource()` for a producer that is a time source (multi_audio
   nodes are) and never `StartNode()`. `MultiAudioNode::TimeSourceOp(
   B_TIMESOURCE_START)` did nothing, so the node stayed `B_STOPPED` and
   `_OutputThread()`, which sends recorded buffers only in `B_STARTED`,
   delivered nothing: recording from a non-default device stayed at 0:00. It
   works for the default device only because the system mixer starts that
   node. The patch queues a `B_START` event there.
   (`usb_audio/multi_audio-diag.patch` is the debug printing that showed
   `run=1`; not meant for upstream.)
2. `docs/hda-two-inputs/multi_audio-buffer.patch` - the buffer size of every
   output is computed from *all* input channels, not from the channels of
   that output. With two stereo outputs (see hda below) the buffer is twice
   as large as the data, the second half is zeros and `size_used` is the full
   size: pulsating sound. The patch adds `_OutputBufferSize()` /
   `_UpdateOutputBufferSize()`. **Not compiled or tested on Haiku.** The
   client (BeAE-Plus) works around the bug by trimming the zero tail.

Open problem, no patch: `BTimeSource::RealTimeFor()` calls `debugger()` when
the performance time is more than 2^24 µs away from the last tuple and the
drift is not 1.0; `media_addon_server` crashed once with this on the project
owner's machine (with a multi_audio time source). The circumstances were not
reproduced, so no change was made. Related: the time-source values of
multi_audio nodes are not consistent between the add-on and the driver's
frame counter.

## hda (`drivers/hda`, `docs/hda-two-inputs`)

### Two ADCs recorded at once (`hda-2adc.patch`)

Stock `hda` opens one recording stream with one ADC; the Media node "HD
Audio" has one output, the second ADC (second input mux) is not part of the
stream. The patch lets one stream carry two converters
(`HDA_MAX_RECORD_CONVERTERS 2` in `driver.h`; `hda_codec.cpp`,
`hda_controller.cpp`, `hda_multi_audio.cpp` build a 4-channel stream, the
second converter uses channel +2) so the node has two stereo outputs. It was
written for ALC1220 with two independent ADC groups; on other codecs the
number of converters and the channel numbering must be checked, and for
upstream it should probably be an option in `hda.settings`. Notes:

- Input pins can be shared by two paths, so `hda_widget_find_input_path()`
  checks only `WIDGET_FLAG_OUTPUT_PATH`.
- The loop in `hda_audio_group_get_widgets()` that enables pins and unmutes
  amplifiers must run over all widgets even if the recording converters are
  limited.
- The "mute" state of the input amplifiers is restored by Haiku after boot; a
  muted second ADC records flat noise.
- Selecting the input is done with the `B_INPUT_MUX` parameter through
  `BDiscreteParameter::SetValue()`; the mux list also contains output pins
  (they give noise).

### Loopback mute controls (`hda-loopback.patch`)

On Realtek codecs the output mixers (widgets 12-15) take the *input mixer*
(widget 11: mic, line in, ...) as one more input, so an analog input can be
heard on the output in hardware, with no latency. `hda_codec.cpp` mutes every
non-active mixer input at init and `hda_create_controls_list()` created no
control for them. The patch adds `hda_create_loopback_controls()` (called from
`hda_create_control_for_complex()`): a mute checkbox "Loopback mute" (checked =
muted) for each mixer input that is another mixer, in the group of the output
pin ("Front", "Rear", "Center/Sub", "Line out"). The default is unchanged
(muted). It is bounded by `MULTI_MAX_CONTROLS` (128); controls are skipped
with a log message if there is no room. Verified: with "Loopback mute" off in
the "Front" group and the line/mic input unmuted, the input is heard in
headphones on the rear green jack; with it on, nothing.
`hda-2adc-and-loopback.patch` contains both hda patches against the stock
tree (`patch -p1` from `src/add-ons/kernel/drivers/audio/`).

BeAE-Plus uses these controls through the parameter web of the system audio
node: it finds the discrete parameters whose name contains "loopback" and
sets them (0 = audible, 1 = muted), and it unmutes the selected input group
(a discrete mute parameter in the group named like the input) while
monitoring. Without the driver controls the monitoring switch is hidden.

## How to build and install

Copy or patch the files in the Haiku tree, `touch` them (jam compares file
times), then for example `jam -q hda` or `jam -q usb_audio` in the generated
directory. Install without touching the system files, then reboot (or
restart the media server):

```
mkdir -p ~/config/non-packaged/add-ons/kernel/drivers/dev/audio/hmulti
cp <built driver> ~/config/non-packaged/add-ons/kernel/drivers/dev/audio/hmulti/
```

To roll back, delete the file and reboot (Shift at boot for the safe mode).

## Contact

Project: https://github.com/grossekatzeru/BeAE-Plus (issues welcome). The
project owner can supply syslogs, `listusb -v` and the media parameter dump
(`~/BeAE_input_params.txt` written by BeAE-Plus) on request.
