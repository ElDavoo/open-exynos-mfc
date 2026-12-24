# Open firmware for Samsung's MFC video codec (Exynos, `s5p-mfc-v10.fw`)

A free, from-scratch replacement for the closed firmware **`s5p-mfc-v10.fw`** of the **MFC (Multi Format Codec)**, the hardware video decoder and encoder in Samsung Exynos chips, for the unchanged Linux driver **`s5p-mfc`** (V4L2). Developed on the Exynos 7870 of the **Samsung Galaxy Tab A 10.1 2016 (SM-T585 / SM-T580)** with a mainline kernel and LineageOS 24 (Android 17).

## State

**H.264 decoding works. Everything else is still missing, so this cannot replace the vendor's file for daily use yet.**

| Format | Decoder | Encoder |
|---|---|---|
| H.264 / AVC (baseline, main, high; interlaced, MBAFF, scaling lists, monochrome) | **works** | missing |
| HEVC / H.265 | missing | missing |
| VP8 | missing | missing |
| MPEG-4, H.263 | missing | missing |

- **170 of 170** H.264 conformance videos are decoded bit-exactly, every picture compared with FFmpeg. The vendor's firmware fails two of them (`FRExt1_Panasonic`, `FRExt2_Panasonic`).
- Plays 720p video in Android through the ROM's own `c2.v4l2.avc.decoder`.
- 20 KB, where the vendor's file for all formats has 778 KB.

Also missing in the H.264 decoder: more than one video at a time, hiding of transmission errors, a change of the resolution within a video, and SEI data. Tested on one SM-T585 only. Other MFC versions (v5 to v12) have the same kind of control processor, as far as known, but other registers.

## How it works

The control processor of the MFC is a small ARM core that starts any firmware. Ours reads the headers of the video, keeps the list of reference pictures, and programs the decoder blocks for every slice. [`REGISTERS.md`](REGISTERS.md) is a reference of the hardware, which has no public documentation: start-up, driver commands, stream unit, buffers, and the order of the registers for each picture and slice.

- `fw/`: the firmware
- `sim/`: runs the same code on a PC and compares its register writes with a recording
- `lab/`: a kernel module and a program to test firmware without the video driver
- `trace/`: records the register accesses of the vendor's firmware
- `conf/make.sh`, `conform.sh`: the conformance tests

## Building

```sh
./mk.sh      # needs clang and lld from an Android NDK, see build.sh; makes out/h264fw.bin
```

To try it, use `out/h264fw.bin` as `/lib/firmware/s5p-mfc-v10.fw` (Android: `/vendor/firmware/`) and load the `s5p-mfc` driver again. Nothing is written to the chip.

## Licence

MIT; the kernel module in `lab/` is GPL-2.0-only or MIT. The vendor's firmware and the conformance videos are not included.

This is interoperability work, not connected to Samsung. It was written with the help of an LLM (Claude).
