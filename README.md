# Open source firmware for Samsung's Exynos MFC video codec (`s5p-mfc-v10.fw`)

A free replacement, written from scratch, for the closed firmware **`s5p-mfc-v10.fw`** of the **Samsung MFC v10** (Multi Format Codec), the hardware video decoder and encoder in Exynos chips. It works with the Linux driver **`s5p-mfc`** (V4L2) without changes to the driver. Developed on the **Exynos 7870** of the **Samsung Galaxy Tab A 10.1 2016 LTE (SM-T585, gtaxllte)** with a mainline-based Linux kernel and LineageOS 24 (Android 17).

It is meant for mainline Linux, postmarketOS, LineageOS and anyone who wants to know how this codec works.

## State

**All decoders and all encoders of the chip work: H.264, HEVC, VP8, MPEG-4, H.263 and MPEG-2, with the unchanged Linux driver.** The driver has some faults of its own, with any firmware; corrections are in [this list](ENCODER.md#faults-of-the-linux-driver).

| Format | Decoder | Encoder |
|---|---|---|
| H.264 / AVC (baseline, main, high; interlaced, MBAFF, scaling lists, monochrome) | works | works |
| HEVC / H.265 (main profile, 8 bit) | works | works |
| VP8 | works | works |
| MPEG-4 Part 2 (simple and advanced simple profile) | works | works |
| H.263 (annexes D, I, J, K, T) | works | works |

Pictures up to 4096x2160, 8 bits per sample. The firmware has 92 KB; the vendor's file has 778 KB.

**Tested on one device only** (SM-T585). Other devices with the Exynos 7870, such as the SM-T580, and other chips with MFC v10 are untested. Other MFC versions (v5 to v9, v11, v12) have other registers; do not expect this file to work there.

## Devices with this chip

The Exynos 7870 (`universal7870`) is in the Samsung Galaxy Tab A 10.1 2016 (SM-T580, **SM-T585**), J7 2016 (SM-J710), J7 Prime (SM-G610), A3 2017 (SM-A320), J5 2017 (SM-J530), J7 2017 / J7 Pro (SM-J730), J7 Nxt / Core (SM-J701), J6 (SM-J600), A6 2018 (SM-A600) and M10 (SM-M105). **Only the SM-T585 was tested.** The others have the same video codec (MFC v10).

## Results

Every picture compared with FFmpeg's, unless said otherwise.

| Test | This firmware | Vendor's firmware |
|---|---|---|
| H.264 conformance videos | 177 of 177 identical | |
| HEVC conformance videos | 134 of 137 identical | 126 of 137 |
| VP8 test vectors | 17 of 17 official ones, 8 of 8 own ones | |
| MPEG-4, 22 own videos | no lost pictures | loses some |
| MPEG-4 B pictures, against FFmpeg | about 70 dB | about 50 dB |
| MPEG-4 global motion, picture turned (`m_gmcrot`), against FFmpeg | 42.4 dB, worst picture 34.0 | 37.5 dB, 26.7 |
| The same with all options of Xvid (`m_xasp`) | 24 of 24 pictures, 39.8 dB | 31 pictures instead of 24 |
| MPEG-2, 12 videos: field and frame pictures, interlaced, all tables, two official test streams | 66 to 76 dB, no lost pictures | the same; both fields in one buffer: only the first one |
| MPEG-1 | 72 dB | the same |
| DivX 3.11, 4 videos | equal to the vendor's in every picture | 52 to 75 dB |
| MPEG-2, 1080 lines interlaced | 6.5 ms per picture | 7.4 ms |

- The three HEVC videos that fail: `INITQP_B` is 10 bit, `PICSIZE_A` and `PICSIZE_B` are 8440 lines high.
- MPEG-4: quality is equal to the vendor's or better. MPEG-4 and H.263 do not prescribe the inverse transform to the last bit, so their pictures are not expected to be identical to FFmpeg's.
- H.263: annexes D, I, J, K and T behave like the vendor's firmware. **Annex F with overlapped motion compensation, which the vendor's firmware leaves out**: 54 instead of 32 dB in the tenth picture of a video with four vectors per macroblock, 41 pictures per second at 352x288 in the worst case; how is in [REGISTERS.md](REGISTERS.md#h263-annex-f). Not together with annex J. Annex S is refused.
- A change of the picture size within a video works in H.264, HEVC and VP8.
- VP8's sign bias, which no encoder and none of the official test videos uses for the golden picture: `lab/vp8bias.py` writes videos with it (all four combinations, vectors from all three reference pictures). 4 of 4, 164 pictures,
  are identical to those of FFmpeg and libvpx. The vendor's firmware fails in all four, for another reason: if a picture says "golden becomes the last one, alternative becomes golden", it does that one after the other, and the alternative
  gets the new golden picture instead of the old one.
- Speed is the same as the vendor's or better: 7.4 to 7.9 ms per picture for 1080p H.264.

In Android 17 with the unchanged `s5p_mfc` driver, through MediaCodec: all five decoders work; the pictures of H.264, HEVC and VP8 are identical to FFmpeg's; seeking works, as do four formats at once, the same format three times at once, and 100 sleep cycles.

### Lost and damaged data

Slices left out, cut off or with a wrong bit (`lab/damage.py`, `lab/conceal.py`), against the undamaged video. Mean PSNR of all pictures; more is better.

| Test | This firmware | Without concealment | Vendor's |
|---|---|---|---|
| HEVC, one of 8 slices left out (3 runs) | 29.0 dB, all pictures | 21.9 dB, 5 of 27 pictures missing | 17.8 dB, 5 missing |
| HEVC, a wrong bit in one of 8 slices (6 runs) | 29.7 dB, worst picture 20.6 | 22.9 dB, 8.0 | 19.8 dB, 4.0 |
| VP8, one of 10 pictures cut off (4 runs) | 46.0 dB | 38.5 dB | 44.0 dB, 6 pictures missing |
| MPEG-2, one of 12 slices damaged (6 runs) | 32.0 dB | | 29.1 dB |

What is missing is copied from the nearest picture. After a fault that stops the core, HEVC goes on with the next slice. A wrong bit within VP8 cannot be noticed: the format has no means for it.

### Encoders

| Test | Result |
|---|---|
| Fixed quantiser, slices compared with the vendor's firmware | identical in 34 of 42 tests (H.264), 32 of 44 (HEVC) and 24 of 34 (MPEG-4, H.263); the rest differ in headers or settings, for reasons that are known |
| Rate control, bits for the same quality | 1.6 to 7.2 % fewer than the vendor's firmware on 4 clips at 4 rates; up to 2.9 % more for recorded screens with much text (H.264) |
| Android's MediaCodec | all five formats; portrait, key pictures on request, new bit rate while encoding, four encoders at the same time, two encoders with two decoders |
| Speed | 1080p with 83 to 93 pictures per second |
| Android's `screenrecord` | works at 720x1280 |

The chip has no B pictures, only one reference picture and no intra refresh. All details, controls and results are in [`ENCODER.md`](ENCODER.md).

Known limits:

- With the unchanged driver of Linux 7.3 to 7.5, sleep while the codec works can stop it or crash the kernel, stopping an encoder in the middle ("flush") fails in about half of the cases, and before 7.5 a video cannot be played again after its end. All of that happens with the vendor's firmware as well and is [corrected in the driver](ENCODER.md#faults-of-the-linux-driver).
- No 10 bit video, no 4:2:2 or 4:4:4.
- MPEG-4 direct mode in B pictures with several video packets gives wrong blocks. The vendor's firmware does the same: it is the hardware.
- MPEG-4 global motion with two or three warping points (turned or enlarged pictures): the core only moves, it does not turn. The firmware gives it the right motion for each macroblock while it works; within a macroblock small errors remain.
- **If the codec hangs** (tried with firmware that breaks on purpose): from an endless loop the driver comes back, one video breaks off and the next one plays after about 4 s. If the codec reads an address
  without a mapping, Linux stops the whole device: `drivers/iommu/exynos-iommu.c` calls `panic("Unrecoverable System MMU Fault!")`, with any firmware. Only the kernel could change that. The firmware must not let it
  happen, that is what the [fuzzing](#security) is for.
- MPEG-2 and MPEG-1 work through the Linux driver (`lab/v4l2dec`), but this driver never decodes the buffer from which it took the headers: send the sequence header alone, before the first picture. The media service of LineageOS does not offer MPEG-2, so Android apps cannot use it.
- DivX 3.11 has no format number in Linux (V4L2) yet, so only `lab/mfctool` can use it. DivX 4 and later are MPEG-4 and work as such.

## Security

A video can come from anybody, and the headers of all formats are taken apart by this firmware. `sim/fuzz.sh` runs the decoders on a PC, with the simulation instead of the hardware and with address and undefined behaviour checks, and feeds them damaged versions of 357 conformance videos. On 26 December 2026 that and reading the code found these faults, now corrected:

- counts taken from the stream without a limit (H.264 HRD parameters, HEVC entry points and slice header extension): a small file could keep the codec busy for minutes
- an endless loop if all reference pictures of an HEVC slice are missing
- numbers used without a check: collocated reference and slice address (HEVC, read far outside of a table), shift values of weighted prediction, 256 references that became 0, tile sizes beyond the picture
- a dependent HEVC slice behind a damaged one, and new parameter sets in the middle of a picture
- a start code directly behind the end of the data, left over from an earlier picture in the same buffer: the codec stopped for good with MPEG-4 and MPEG-2 if a header came alone, and with HEVC in one case (found on the tablet, the simulation does not know this property of the hardware)

After that 348,000 inputs found nothing more, nor did another 339,000 for the handling of lost data, MPEG-2 and DivX added later, and the simulation gives the same register writes as before for 401 conformance videos. On the tablet the corrected firmware still decodes H.264 178 of 178, HEVC 140 of 143 (the three above) and VP8 25 of 25 test videos like FFmpeg, and the 47 for MPEG-4 and H.263 exactly like the version before. The codec only reaches the memory that the driver maps for it (IOMMU). Not covered: the encoders, whose input comes from the driver.

## Build

You need clang, lld and llvm-objcopy, for example from the Android NDK:

```sh
NDK=/path/to/android-ndk ./mk.sh     # or without NDK= if the LLVM tools are in PATH
```

The result is `out/mfcfw.bin`.

## Install

The driver loads the firmware from a file. Nothing is written to the codec or to any chip: with the old file back, everything is as before.

**Keep a copy of your original `s5p-mfc-v10.fw` first.** It cannot be downloaded from here.

Try it without changing anything (rooted Android; lasts until the next restart):

```sh
./swap.sh out/mfcfw.bin      # puts it over /vendor/firmware/s5p-mfc-v10.fw and loads the driver again
./swap.sh original           # back
```

To install it, put `out/mfcfw.bin` where your system has the file, under the name `s5p-mfc-v10.fw` (Linux: `/lib/firmware/`, Android: `/vendor/firmware/`), and load the `s5p-mfc` driver again or restart. The path of the driver module in `swap.sh` is the one of the test device.

## Test

The test videos and the vendor's firmware are not included. The scripts use `adb` with a rooted device; set `ANDROID_SERIAL` if more than one is attached. They need FFmpeg and Python on the PC.

1. Put the conformance videos in `conf/src/` (H.264, from the ITU/JVT test suite), `conf/hevc/src/` (HEVC, ITU) and `conf/vp8/src/` (VP8 test vectors of the WebM project).
2. `conf/make.sh` and `conf/make2.sh` make the input files and FFmpeg's checksum of every picture.
3. Build the tools: `NDK=... lab/tool.sh mfctool` for the test program, `KDIR=/path/to/kernel/build lab/build.sh` for the kernel module `mfclab`, which gives the test program the codec in place of `s5p-mfc`.
4. Run `./streams.sh` once: it makes small test videos with FFmpeg, and `lab.sh load` copies them to the device. Then `./lab.sh load`, then `./conform.sh out/mfcfw.bin CODEC NAMES...` (codec 0 H.264, 17 HEVC, 14 VP8, 3 MPEG-4, 8 H.263), then `./lab.sh unload`.

Without conformance videos, `./lab.sh run out/mfcfw.bin NAME` decodes one of the videos of `streams.sh` and compares it (H.264 names; `CODEC=17` and so on for those of `streams2.sh`).

A firmware with a fault can hang the whole device until a restart. That is no damage, but do not test on a device with unsaved work.

## How it works, and how it was found out

The control processor of the MFC is a small ARM core (ARM946E-S) that starts any firmware: there is no signature check. Ours reads the headers of the video, keeps the list of reference pictures, and programs the decoder blocks for every slice.

[`REGISTERS.md`](REGISTERS.md) describes the hardware, which has no public documentation: processor, commands of the driver, memory, stream unit, bit reader, and the registers for each of the five formats.

[`ENCODER.md`](ENCODER.md) does the same for the encoders and lists the faults of the vendor's firmware and of the Linux driver.

It was found out in two ways: own programs running on the chip, and recordings of the register accesses that the vendor's firmware makes while it decodes known videos. What the hardware does was written down, and the code was written from that. The repository holds no code of the vendor, no disassembly and no recording.

| Directory | Contents |
|---|---|
| `fw/` | the firmware |
| `sim/` | runs the same code on a PC and compares its register writes with a recording; `sim/fuzz.sh`: random input |
| `lab/` | a kernel module and programs to test firmware without the video driver |
| `trace/` | records the register accesses of a firmware |
| `conf/`, `conform.sh` | the conformance tests |

## See also

- [open-exynos-gnss-firmware](https://github.com/ElDavoo/open-exynos-gnss-firmware) and [open-exynos-gnss](https://github.com/ElDavoo/open-exynos-gnss): open GPS, GLONASS and BeiDou for the same chip
- [open-qca9377-firmware](https://github.com/ElDavoo/open-qca9377-firmware): open firmware for the Wi-Fi chip of the same tablet (Qualcomm QCA9377, ath10k)

## Licence

MIT; the kernel module in `lab/` is GPL-2.0-only or MIT. The vendor's firmware and the test videos are not included.

This is interoperability work. It is not connected to Samsung. It was written with the help of an LLM (Claude).
