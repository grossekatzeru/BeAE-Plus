# Behringer BCA2000 on Haiku — notes (not implemented yet)

Status: research only. No code written, nothing tested. Waiting for the device.

## Why not usb_audio directly
The BCA2000 uses a proprietary start-up: it enumerates in a "boot" mode and needs
firmware + FPGA bitstream uploaded by the host. Old Linux/ALSA discussions
(linux-audio-user, 2005) say it is not class compliant and unsupported.
snd-usb-bcd2000 is for a different device (BCD2000 DJ controller, MIDI only).

## Reference
https://github.com/btsimonh/Behringer-BCA-2000-ASIO-driver (BSD-3, fork of
nikkov/Win-Widget). Userland Windows ASIO driver using LibUsbK, ~6.5k lines.
Useful files:
- `uaclib/USBAudioDevice.cpp`: boot-mode detection (~l.228), firmware upload with
  vendor control requests (~l.426-480, file `BCA2000-2106-firmwarebin.bin`, 8 KB),
  FPGA upload (~l.592-625, file `BCA2000-2106-fpga.bin`, sent as command 0x10 on
  endpoint 0x01 via `PostBCACmd`), control commands `PostBCAControl02/12`.
- `uaclib/descriptors.*`, `usb_audio.h`: it parses standard UAC descriptors after
  the upload, so the device probably looks UAC-like once started (UNVERIFIED).
- `firmware/`: only a disassembler control file; the .bin files are NOT in the repo.
- the project wiki explains how to extract the firmware from `BCA2000.sys`.

## Plan (estimate 12-25 h instead of 30-60 h)
1. User: connect the device to Haiku, send `listusb -v` (boot mode, before any upload).
2. User: extract firmware (8 KB) and FPGA image from the Windows Behringer driver
   (the files must not be redistributed in this repo).
3. Claude: small Haiku userland loader (USB kit) that uploads firmware and FPGA (~4-6 h).
4. After the upload: `listusb -v` again. If standard Audio interfaces appear, adapt
   `drivers/usb_audio` (1-5 h); otherwise write a dedicated multi_audio driver.
5. MIDI part separately (1 in / 2 out).

Hardware facts (Sound On Sound review, 2005): USB 2.0, up to 8 ch in/out, 24 bit/96 kHz,
ADAT/S-MUX, USB 1.1 gives fewer channels.
