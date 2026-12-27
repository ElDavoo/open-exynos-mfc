# Samsung MFC v10 (Exynos 7870): the encoders

How the hardware encodes H.264, HEVC, VP8, MPEG-4 and H.263, what a driver can ask for, and how our firmware (`fw/enc*.c`) does it. It was found by recording what the vendor's firmware writes for known pictures (`trace/`), and by changing single registers and looking at the streams (`lab/mfcenc.c`). [REGISTERS.md](REGISTERS.md) describes the processor, the memory and the decoders; what is there is not repeated here.

"Tested" means that changing the value changed the stream as described. Everything marked with (?) is a guess.

Contents: [what the core can do](#what-the-core-can-do), [start](#start-of-the-core), [bit writer](#bit-writer), [stream buffer](#stream-buffer), [registers for all formats](#registers-for-all-formats), [slices](#slices), [H.264](#h264), [HEVC](#hevc), [MPEG-4 and H.263](#mpeg-4-and-h263), [VP8](#vp8), [rate unit](#rate-unit-of-the-core), [driver interface](#driver-interface), [controls of the Linux driver](#controls-of-the-linux-driver), [our rate control](#our-rate-control), [faults](#faults-of-the-original), [tests](#tests)

## What the core can do

The core does all the work on macroblocks: motion search, choice of the modes, transform, entropy coding, reconstruction, deblocking. The firmware writes the headers, chooses the QP, and keeps the reference pictures.

This chip has a small version of the encoder. The features below have registers or driver options in other versions, but here the vendor's firmware forces them off, and switching them on by hand has no effect or gives wrong streams (tested):

| Feature | Here |
|---|---|
| B pictures | no |
| more than one reference picture | no; the one can be any stored picture |
| H.264 8x8 transform | the flag can be written, the core never chooses it |
| interlaced video | no |
| intra refresh of single macroblocks (0x5aa4, 0x5aa8, 0x5ab0, 0x5ab4) | no effect |
| search range | at most 64 pixels to each side and 48 up and down |
| HEVC | blocks of 32 and 16, transforms of 8 only, no SAO |

Intra refresh by I slices inside of P pictures does not work either: the core hangs when the type registers (+0x14) change between two slices, also when only 0x5014, 0x5420, 0x5a14 or the pair 0x1014 and 0x2014 changes (tested).

Speed: 1920x1088 takes about 9.2 ms (H.264), 9.4 ms (HEVC), 9.8 ms (MPEG-4), 10.2 ms (VP8): more than 95 pictures per second.

## Start of the core

1. Reset as for a decoder.
2. Format number (0 H.264, 1 MPEG-4 and H.263, 4 VP8, 6 HEVC) to the +0x04 registers, as for a decoder.
3. **1 instead of 0** to 0x1000, 0x2000, 0x303c, 0x5000, 0x5400, 0x5600, 0x5800, 0x5a00, 0x6000, 0x8000, 0x9000, 0xa000, 0xb000, 0xc000, 0xe04c: this makes it an encoder.
4. Line memories: 1 for "in the core", 0 for "in the work memory", to 0x20fc, 0x52cc, 0x5acc, 0x6074, 0x80fc, 0xb088, and the opposite to 0xb084. The ones in the core are enough for 1620 macroblocks.
5. Registers of the picture, output buffer, headers (see below).
6. For each slice: position, QP, slice header, then 0x3090 = 1, 0x0030 = 0xa00 and 0 (clear interrupts), 0x1038 = 0, 0x1030 = 1.
7. Wait for 0x1038 bit 0 (the slice is done), write 0 to it, wait until 0x7018 is 0 (the bus is quiet), then 0x3044 = 8.
8. After the last slice: 0x3040 = 0x10, wait for 0x3140 bit 2, clear it. 0x301c is the number of bytes.

Interrupts in 0x002c: 0x200 the slice is done, 0x800 the stream buffer is full.

A picture has to be coded in order. Going back to a slice in the middle hangs the core, and one such test hung the whole tablet. Coding a whole picture again (from step 1) works at any time, as long as the reference is still there.

## Bit writer

| Register | Use |
|---|---|
| 0x3044 | 1, 4, 0: start a unit; then wait for 0x311c bit 0. 8: the core goes on from here |
| 0x3054 | one byte as it is, without emulation prevention: for start codes |
| 0x3400 + 4n | writes n bits, 1 to 31 |
| 0x3480 | 32 bits (start codes of MPEG-4) |
| 0x3508, 0x350c | ue(v), se(v) |
| 0x3110 | bits of this unit so far, header included |
| 0x3024 | emulation prevention bytes since the output was set up |
| 0x301c | bytes in the memory; exact only after the flush of step 8 |

Between two slices there must be no flush: it writes padding that breaks the stream (tested).

## Stream buffer

Set-up: 0x3124 = 0, wait until 0x304c is 0, 0x3048 = 1, 0x3060 = 0, 0x306c = 0x10, 0x3068 = 0, 0x3064 = 0, 0x3034 = 3, 0x303c = 1, 0x3038 = emulation prevention on, addresses, 0x3144 = 0, 0x3048 = 4, 0x3040 = 1, 4, wait for 0x3118 bit 0.

| Register | Use |
|---|---|
| 0x3000 | start, a multiple of 16: otherwise the bytes before it are cleared |
| 0x3004, 0x3008 | the middle |
| 0x300c | end |
| 0x3144 | bit 1: full |

When the buffer is full the core waits, until it gets new addresses and 0x3144 = 0. It has then written a few hundred bytes more than fit. The vendor's firmware answers 16 and goes on with the next buffer from the host; Linux does not know this answer. Ours lets the core write from the beginning again, throws the picture away and codes it with a coarser quantiser. The end that we give is 512 bytes before the real one (tested: nothing is written behind the buffer).

## Registers for all formats

Sizes. "Units" are macroblocks, for HEVC coding tree blocks:

| Value | Registers |
|---|---|
| width in units | 0x100c, 0x200c, 0x500c, 0x520c, 0x540c, 0x560c, 0x600c, 0x800c, 0x900c, 0xb00c, 0xc00c, 0xe02c |
| height in units | 0x1010, 0x2010, 0x5010, 0x5210, 0x5410, 0x5610, 0x6010, 0x8010, 0x9010, 0xb0a8, 0xc208, 0xe030 |
| width in macroblocks | 0x5018, 0x5224, 0x5620 |
| height in macroblocks | 0x501c, 0x5228, 0x5624 |
| 16 * width in macroblocks | 0x5218, 0x5418, 0x5618, 0x5818, 0x5a18, 0x9030, 0xb0a0, 0xc200 |
| 16 * height in macroblocks | 0x521c, 0x541c, 0x561c, 0x581c, 0x5a1c, 0x9034, 0xb0a4, 0xc204 |
| type of the picture: 0 I, 1 P | 0x1014, 0x2014, 0x5014, 0x5214, 0x5420, 0x5614, 0x5814, 0x5a14, 0x6014, 0x8014, 0x9014, 0xb010, 0xc010, 0xe000 |

Source picture. The unit at 0xb100 reads the chroma a second time:

| Registers | Value |
|---|---|
| 0x5058, 0xb100 | 0 CbCr, 1 CrCb |
| 0x505c, 0x5060; 0xb104, 0xb108 | size in pixels. What is outside is filled with the last row and column |
| 0x5068, 0x506c; 0xb10c | addresses of luma and chroma |
| 0x5074, 0x5078; 0xb118 | bytes per row |
| 0x5080, 0x5084, 0x5088, 0x508c; 0xb120, 0xb124, 0xb128 | 1: fill with this colour (Y, Cb, Cr) instead |

Motion search and choice of the modes:

| Register | Value |
|---|---|
| 0x5294, 0x5298 | search range in pixels |
| 0x5300 + 4 QP | 52 values: what a bit is worth for the motion search (tested, see [tuning](#tuning)) |
| 0xb500 + 4 QP | 52 values: the same for the choice of the modes |
| 0xc07c | tested: a bias in the choice of the intra modes (?) |
| 0xc030 | 1: no intra prediction of 4x4 blocks |
| 0x525c, 0x5a5c | the reference has motion vectors of its own |
| 0x5aac | 1 for the first P picture after an I picture |
| 0x5274, 0x5278 | n << 13 \| n: distance to the reference in relation to the reference's own distance, 256 = 1. The search starts at the scaled vectors |
| 0x527c | 1 |

Reference and reconstruction. Strides are a multiple of 64. Reconstructed luma is stored in tiles of 64x32 pixels, chroma row by row:

| Register | Value |
|---|---|
| 0xa100, 0xa104 | luma of the reference |
| 0xa180 + 4n | chroma of stored picture n |
| 0x9040, 0x9044 | n of the reference |
| 0xa084, 0xa088 | stride |
| 0x6038, 0x603c | luma and chroma of the reconstruction |
| 0x602c, 0x6030 | stride |

Each stored picture also has a motion memory:

| Part | Bytes | Registers |
|---|---|---|
| 4 bits per macroblock (H.264), or other flags (MPEG-4) | H.264 (n + 63) / 64 * 32, MPEG-4 (n + 127) / 128 * 16 for n macroblocks, others none | H.264 0x5a88 reference, 0x5a9c this one; MPEG-4 0x5288, 0x801c |
| motion vectors | (w + 3) * (h + 3) * 8, rounded up to 32; HEVC with 32 instead of 8, in units | 0x5280 reference, 0x5a94 this one |
| a small picture for the first step of the search, in columns of 128 pixels | per column 64 for each row of macroblocks | 0x529c, 0x52a0 reference, 0x6064 this one, 0x52a8 and 0x606c bytes of a column |

Other fixed values: 0x1058 (see slices), 0x545c = 1, 0x6044 = 1, 0x6060 = 1, 0x6098 = 1, and zeros; see the tables in the source.

## Slices

| Register | Use |
|---|---|
| 0x102c | 1 before the first slice of a picture |
| 0x1024, 0x1028 | column and row of the first unit |
| 0x1044 | number of the last unit |
| 0x2034 | QP |
| 0x1040 | 0 the whole picture, 1 the slice ends at 0x1044, 2 it ends by its size |
| 0x1048 | with 2: the slice ends some time after this number of bits |
| 0x1050 | with 2: the vendor's firmware writes another limit, no effect found |
| 0x1058 | 16, HEVC 5: units between the decision to end a slice and its end. Smaller values than the pipeline is long: slices never end (tested) |
| 0x10b4 | afterwards: row << 16 \| column of the next unit |

With size limits (mode 2) the motion search is 16 to 20 macroblocks ahead of the bit writer, and all of these still go into the slice. So a slice is up to twice as large as intended when the picture gets more complex. The vendor's firmware lives with this: for a limit of 1900 bytes we saw slices of 4307 bytes (H.264) and 2962 (HEVC), and most others are only 400 to 700 bytes long. Ours measures how far the last slices went over the mark and moves it. If a slice is too large all the same, the picture is coded once more with this slice divided: the others come out the same, because slices do not depend on each other. No slice is larger than the limit (tested with 1700 slices), and the streams are 1 to 9 % smaller.

## H.264

Baseline, constrained baseline, main and high profile; 4x4 transform, one reference.

| Register | Value |
|---|---|
| +0x08 registers | 0 baseline, 1 main, 2 high |
| 0x2108, 0xb028 | CABAC |
| 0x2110 | 1 before each slice with CABAC. Without it the core hangs |
| 0x2114 | 1 for P pictures. Must be 0 for I pictures |
| 0x2124, 0xb024, 0xc028 | constrained intra prediction |
| 0x2150, 0x2154, 0x2158 | disable_deblocking_filter_idc, and both offsets * 2 |
| 0x5a64 | the reference is a long-term one |
| 0xb03c | baseline profile |

Work memory, one after the other, for w macroblocks per row:

| Bytes | Registers | Use |
|---|---|---|
| 64 w | 0xb01c, 0xc020 | intra prediction |
| 32 (w + 1) | 0x2020 | entropy coder |
| 16 (w + 3) | 0x5254, 0x5a54 | motion vectors |
| 512 w + 2048 | 0x6050 | deblocking, output |

Every I picture is an IDR picture. Temporal layers use long-term references, as the vendor's firmware does, with a prefix NAL unit (type 14) before each slice.

## HEVC

Main and main still picture profile. Coding tree blocks of 32, coding blocks of 32 and 16, transforms of 8.

| Register | Value |
|---|---|
| 0x2090, 0x2094, 0x6100, 0x6104 | size in pixels, whole macroblocks |
| 0xb0c0, 0xb0c8 | size in units |
| 0xb0cc | 1 for I pictures |
| 0x2a40, 0x2a44, 0x5260, 0x5a60 | 1 for P pictures |
| 0x2a24 | wavefront: the core stops after each row (0x1134 bit 0), 0x1134 = 0 and 0x1130 = 1 go on |
| 0x2a2c, 0xb0d4 | lossless |
| 0x2a48 | cu_qp_delta is in the stream |
| 0x2a50, 0xb024 | constrained intra prediction |
| 0x2a54 = 1, 0x6118 = 3 (else 2) | no deblocking |
| 0x2a58 | deblocking across slices |
| 0x2a78, 0x5a90 | number of merge candidates |
| 0xb0b4, 0xc210 | strong intra smoothing |
| 0x6120, 0xb02c | chroma QP offsets, 5 bits each: Cb, Cr << 5 |
| 0x6124, 0x6128 | beta and tc offsets |
| 0x5a64, 0x5a68 | 1 << 16 \| 1: the reference is no long-term one |
| 0x5a6c | distance to the reference, twice (<< 16) |
| 0x5a70 | 0x100 << 13 \| 0x100 for P pictures |
| 0x5a74, 0x5a78 | the scale of the vectors as in 0x5274 |
| 0x5a80 | motion memory of the reference |
| 0x9040, 0x9044, 0xa180 | index 0 with the chroma of the reference: other indices are wrong |

Work memory for c units per row: 64 per macroblock (0xb01c, 0xc020), 32 (c + 3) (0x5254, 0x5a54), then 1024 c + 2048 (0x6050).

A picture that is only one unit wide hangs the core. The vendor's firmware hangs with it. Ours codes a wider one and cuts it in the header. The motion memory from the driver is too small for that, so it is taken from the work memory.

With wavefront, the entry points are in the slice header, before the data. The firmware notes the bits at the end of each row (0x3110, 0x3024), and then writes the header into the space that it left free and moves the parts together with the copy engine.

## MPEG-4 and H.263

Simple profile, and advanced simple profile with quarter pixel motion vectors; H.263 baseline, with the extended header for sizes that are not standard.

| Register | Value |
|---|---|
| 0x2600 | type of the picture |
| 0x2604, 0x803c | H.263: 7, else 0 (intra_dc_vlc_thr) |
| 0x2620, 0x5650, 0x5ad4, 0x9038 | quarter pixel |
| 0x2624, 0x2628 | length code of the vectors (fcode); H.263 1 and 3 |
| 0x5208, 0x5608 and the +0x08 registers | H.263 |
| 0x8040 | QP (as in 0x2034) |
| 0x903c | rounding type of the vectors with half pixels. The original always uses 0; ours alternates in MPEG-4 and in H.263 with the extended header, which saves 0.5 to 0.8 % (tested) |
| 0x5254, 0x5a54 | work memory, 16 (w + 3) bytes |

Before each packet the unit has to be started again (0x3044 = 1, 4, 0), or 0x3110 counts on. Slices of H.263 are groups of blocks, always whole rows.

## VP8

The core writes two streams at the same time: the unit at 0x3000 the coefficients, a second one at 0x3600 the header and the modes. The vendor's firmware and ours let the first part go to the buffer of the driver and the coefficients to the work memory, and copy them behind it.

| Register | Use |
|---|---|
| 0x3600, 0x3608, 0x3610 to 0x361c, 0x3660, 0x3664 | second unit: as 0x3044, 0x3040, 0x3000 to 0x300c, 0x3144, 0x3140 |
| 0x3638 | its bits |
| 0x3900 + 4n | n bits as they are, for the first 10 bytes |
| 0x29f4 | bool coder: probability << 12 \| n << 8 \| value |
| 0x29c4, 0x29c8 | the core writes the updates of the coefficient probabilities itself |
| 0x29a0, 0x29a4, 0x29a8 | addresses of the tables of coefficient probabilities |
| 0x29e8, 0x29ec, 0x29dc, 0x29e0, 0x29e4 | counts of the coefficients: addresses, 1 store or 0 load, start |
| 0x29d8 | 1: there are no counts yet |
| 0x29d0, 0x29d4 | statistics of the picture: number, value |
| 0x29f0 | reference: 0 last, 2 golden, 3 alternate |
| 0x2900 | 1 for key pictures |
| 0x2904 | profile |
| 0x2908 | log2 of the number of coefficient partitions |
| 0x292c, 0x6024 | QP index |
| 0x295c | 1 for P pictures |
| 0x2910, 0x2944 ... | segments, not used |
| 0x60a8, 0x60ac | simple loop filter, level |

Statistics, by number: 0 macroblocks with coefficients; 1 intra, 2 last, 3 golden or alternate; 4 to 8 luma modes DC, V, H, TM, B; 9 to 12 chroma modes; then 21 numbers for each component of the vectors: 8 for the values 0 to 7, 10 for ones in the bits of long values (bit 3 also where it is not written), long ones, long ones below 16, negative ones.

Several partitions: after each row the core stops (0x1134, 0x1130 as for HEVC), and the firmware saves and loads the state of the unit: 0x3014, 0x301c, 0x3060, 0x3068, 0x3064, 0x30a0 to 0x30b0, 0x3084, 0x3110, 0x30f0, 0x30f8. No partition may be empty, so small pictures get fewer.

Copy engine: 0x2f04 = 1, 0x2f20 = 0, 0x2f2c = 0, 0x2f1c source, 0x2f28 destination (any byte), 0x2f14 length (a multiple of 16), 0x2f00 = 1, wait for 0x2f08.

## Rate unit of the core

The core can change the QP from macroblock to macroblock. It works like TM5, the test model of MPEG-2: QP = 52 d / r plus something for the activity. We leave it off: one QP for the whole picture gives better pictures for the same bits (tested), and each picture can be coded twice if its size is wrong.

| Register | Use |
|---|---|
| 0xe000 | type of the picture |
| 0xe004 | QP \| (within the picture) << 8 \| (between pictures) << 9 |
| 0xe008 | largest << 8 \| smallest QP |
| 0xe00c | d, fill of the virtual buffer |
| 0xe010 | r, reaction |
| 0xe014 | weight << 16 \| wanted bits per macroblock |
| 0xe018 | the QP that came out |
| 0xe020 | largest step |
| 0x2060, 0x2064, 0x2068 | afterwards: intra macroblocks, sum of the QPs, inter macroblocks |
| 0x206c, 0x2070 | sums of the vectors |

## Driver interface

Host registers of command 4 (header) and 5 (picture), numbers of the Linux driver. "Result": written by the firmware.

| Register | Use |
|---|---|
| 0xf778, 0xf77c, 0xf780 | size, cropping |
| 0xf784 | options: bits 0-1 leave out pictures (1 by the level, 2 by the buffer), 2 header together with the first picture, 3 slices, 4 intra refresh, 7 tiled source, 8 tiled reconstruction |
| 0xf788 | profile \| level << 8 \| tier << 16 |
| 0xf78c, 0xf790 | receiver's buffer in KB, first delay in ms |
| 0xf794 | fixed QPs: I \| P << 8 \| B << 16 |
| 0xf798 | QP \| rate control within pictures << 8 \| between pictures << 9 |
| 0xf79c | largest QP << 8 \| smallest |
| 0xf7a4 | 1 tight, 2 loose rate control |
| 0xf7a8 | what the control within pictures looks at (no effect found) |
| 0xf7ac | colour for the outside: 1 << 31 \| Cr << 16 \| Cb << 8 \| Y |
| 0xf7b4, 0xf7b8 | search range |
| 0xf890, 0xf894 | result: number of stored pictures, bytes of work memory |
| 0xf8c0 + 4n, 0xf904 + 4n, 0xf948 + 4n | stored pictures: luma, chroma, motion memory |
| 0xf98c | work memory |
| 0xf9e0, 0xf9e4; 0xf9ec, 0xf9f0 | source, bytes per row |
| 0xf9f8, 0xf9fc | stream buffer, size |
| 0xfa04 | changes: bit 0 key picture distance, 1 pictures per second, 2 bit rate |
| 0xfa08 | macroblocks for intra refresh |
| 0xfa0c | distance of key pictures (0: only the first) \| B pictures << 16 |
| 0xfa10, 0xfa14, 0xfa18 | slices: 0 one, 1 by macroblocks, 2 by bits; number of macroblocks; number of bits |
| 0xfa1c | this picture: 1 I picture, 2 not coded |
| 0xfa20 | pictures per second: number << 16 \| divisor |
| 0xfa24 | bits per second |
| 0xfa70, 0xfa74 | result: the source that is done |
| 0xfa80, 0xfa84, 0xfa88 | result: bytes, type (1 I, 2 P, 4 left out, 7 none), number |
| 0xfa9c, 0xfaa0 | result: reconstruction |
| 0xfaec | result: QP. Only ours, for tests |
| 0xfb54 | H.264: 0 CABAC, 1-2 deblocking, 4 open GOP, 5 aspect ratio, 8 QPs of layers, 12-13 8x8 transform, 14 constrained intra, 25 frame packing message, 29 headers before each IDR picture |
| 0xfb4c, 0xfb50 | H.264: aspect ratio code, width << 16 \| height |
| 0xfb5c, 0xfb60 | H.264: deblocking offsets |
| 0xfb64 | H.264: I picture distance with open GOP |
| 0xfbac | temporal layers \| type << 3 |
| 0xfbb0 + 4n | QPs of the layers |
| 0xfd18 + 4n | bit rates of the layers, each for this layer alone |
| 0xfdb0 | VP8: 3-6 partitions, 10 no 4x4 intra, 12 no IVF headers |
| 0xfdd4 | HEVC: 3-4 key pictures (1 CRA, 2 IDR), 5 constrained intra, 6 lossless, 7 wavefront, 8 no deblocking, 9 deblocking across slices, 11 QPs of layers, 15 strong smoothing, 17 no temporal vectors, 18-20 merge candidates - 1, 26 headers before each key picture |
| 0xfdd8 | HEVC: refresh period |
| 0xfddc | HEVC: chroma QP offsets, signed, 5 bits each: Cb, Cr << 5. Linux never writes it |
| 0xfde0, 0xfde4 | HEVC: beta and tc offsets |

The answers of the firmware: 4 header done, 13 picture done, 9 end of stream. Command 9 with a source codes it as the last picture.

With slices the vendor's firmware answers 15 for each slice and expects the host to go on. Linux handles this wrongly: it takes the next source picture for the reference. So ours always answers once, with all slices.

## Controls of the Linux driver

All `V4L2_CID_MPEG_...` controls that `s5p_mfc_enc.c` has, and what comes out with this firmware. "As the original": it makes no difference on this chip with the vendor's firmware either.

| Control | State |
|---|---|
| VIDEO_GOP_SIZE, FORCE_KEY_FRAME, FORCE_FRAME_TYPE | done. All I pictures are key pictures |
| VIDEO_HEADER_MODE, PREPEND_SPSPPS_TO_IDR | done, H.264 and HEVC |
| VIDEO_MULTI_SLICE_MODE, MAX_MB, MAX_BYTES | done: H.264, HEVC, MPEG-4 (packets), H.263 (groups). The limit in bytes is strict |
| VIDEO_CYCLIC_INTRA_REFRESH_MB | no effect, as the original: see below |
| MFC51_VIDEO_PADDING, PADDING_YUV | done |
| VIDEO_FRAME_RC_ENABLE, BITRATE, RC_REACTION_COEFF | done, see [our rate control](#our-rate-control) |
| VIDEO_MB_RC_ENABLE, ADAPTIVE_RC_DARK, SMOOTH, STATIC, ACTIVITY | accepted; the QP does not change within a picture |
| MFC51_VIDEO_RC_FIXED_TARGET_BIT | the driver does not pass it on |
| VIDEO_FRAME_SKIP_MODE, MFC51_VIDEO_FRAME_SKIP_MODE, VBV_SIZE, H264_CPB_SIZE | done |
| MV_H_SEARCH_RANGE, MV_V_SEARCH_RANGE | done, up to 64 and 48 |
| VIDEO_B_FRAMES | no B pictures, as the original |
| REF_NUMBER_FOR_PFRAMES, H264_NUM_REF_PIC_FOR_P, VPX_NUM_REF_FRAMES | one reference, as the original |
| H264_PROFILE | done, but the driver passes on wrong numbers: see [faults](#faults-of-the-linux-driver) |
| H264_LEVEL, MPEG4_LEVEL, HEVC_LEVEL, HEVC_TIER | done; raised if the picture or the rate need more |
| H264_LOOP_FILTER_MODE, ALPHA, BETA | done, also negative offsets |
| H264_ENTROPY_MODE | done |
| H264_8X8_TRANSFORM | not used, as the original |
| all I, P, MIN and MAX QPs | done; the QPs for B pictures are not needed |
| H264_VUI_SAR_ENABLE, SAR_IDC, EXT_SAR_WIDTH, EXT_SAR_HEIGHT | done |
| GOP_CLOSURE, H264_I_PERIOD | done: I pictures with this distance, all of them IDR |
| MPEG4_PROFILE | done; advanced simple uses quarter pixel vectors |
| MPEG4_QPEL | the driver does not pass it on |
| VPX_NUM_PARTITIONS, IMD_DISABLE_4X4, FILTER_LEVEL, VP8_PROFILE | done |
| VPX_FILTER_SHARPNESS, GOLDEN_FRAME_REF_PERIOD, GOLDEN_FRAME_SEL | the driver does not pass them on |
| HEVC_PROFILE | done: main, main still picture |
| HEVC_FRAME_RATE_RESOLUTION | done |
| HEVC_REFRESH_TYPE, REFRESH_PERIOD | done |
| HEVC_CONST_INTRA_PRED, LOSSLESS_CU, WAVEFRONT, LOOP_FILTER_MODE, LF offsets, STRONG_SMOOTHING, TMV_PREDICTION, MAX_NUM_MERGE_MV_MINUS1 | done |
| HEVC_HIER_CODING_TYPE, LAYER, HIER_QP, L0 to L6 QP and BR | done with P pictures |
| HEVC_MAX_PARTITION_DEPTH, INTRA_PU_SPLIT, GENERAL_PB, TEMPORAL_ID | no difference, as the original |
| HEVC_WITHOUT_STARTCODE, SIZE_OF_LENGTH_FIELD | no effect, as the original |

## Our rate control

`fw/enc_rate.c`. One QP per picture. For pictures of one kind, bits * step^1.19 changes little from one to the next. So the last pictures tell which quantiser step gives the wanted size.

- What was used too much is paid back within half a second ("tight") or a second ("loose"). What was used too little is kept for a quarter of this time.
- I pictures get so many bits that they have about the same quality as the P pictures after them.
- If a picture is much larger than the limit (a cut, the first picture), it is coded again with a coarser step. A key picture that came out at less than half of its bits is also coded again. At most two more tries: 1080p with 30 pictures per second leaves time for three.
- A P picture that costs more than four times what the last ones did is a cut. It teaches the cost of I pictures too.
- The QP of P pictures moves by 1 to 4 at a time.
- An I picture coarser than QP 44 may have three times the bits, as it stays visible for a long time.
- Temporal layers get coarser quantisers from layer to layer (3, 5, 6, 7, 8, 9 QP steps of H.264, tested), and the pattern as a whole has the wanted rate. If the host gives rates for the layers, each has its own account.
- If pictures may be left out, a P picture that would not fit into the receiver's buffer is not coded.
- A picture that does not fit into the driver's buffer is coded again with a much coarser step, whatever the settings are.

### Tuning

Changes against the constants of the vendor's firmware, bits for the same quality (Bjøntegaard, 4 rates, 4 sequences):

| Format | Change | Effect |
|---|---|---|
| H.264 | 0xc07c 16 instead of 35, motion weights 0x5300 * 0.85 | -0.8 % |
| HEVC | five merge candidates when the control is left at 0 | -5 % |
| MPEG-4, H.263 | 0x5300 = QP / 2 | -1.9 % (PSNR), -4.5 % (SSIM) |
| VP8 | 0xc07c 0 instead of 60 | -0.3 % |

`-DSAME` builds with the original's constants. The slices are then the same bits as the original's.

## Faults of the original

Found with `lab/enctest.py`; ours does not have them unless noted.

- Slices of a limited size are larger than the limit.
- H.264: negative deblocking offsets give a wrong picture parameter set, and the stream cannot be decoded. Positive ones have half the effect that V4L2 defines.
- H.264: the I pictures at the GOP distance are not IDR pictures, so nobody can start there.
- HEVC: a picture 32 pixels wide or narrower hangs the core.
- HEVC: a forced key picture is a normal picture with I slices (TRAIL_R).
- MPEG-4: the time is wrong once per second with some picture rates. H.263: the time stops at 255.
- MPEG-4, H.263: with GOP size 0 (as Android asks for) the rate control stays at the coarsest quantiser.
- VP8: the QPs of the layers are ignored; with 4 or more layers the rate is far off.
- A full stream buffer gives an answer that Linux does not know.

### Faults of the Linux driver

They happen with any firmware. Corrections: [branch `s5p-mfc-fixes`](https://github.com/ElDavoo/linux-exynos7870/commits/s5p-mfc-fixes), [pull request](https://github.com/alessandro-fontana/linux-exynos7870/pull/5), tested as a module for kernel 7.3.8 with the vendor's firmware and ours. `lab/driver.sh` shows the first four.

| Fault | with the vendor's firmware | corrected |
|---|---|---|
| `V4L2_CID_MPEG_VIDEO_H264_PROFILE`: the driver passes on the numbers of MFC v5 (main 0, high 1, baseline 2). This core counts baseline 0, main 1, high 2, constrained baseline 3 | asked for baseline: high; main: baseline; high: main | the wanted one |
| VP8: `s5p_mfc_set_enc_params_vp8()` writes the picture rate into 0xf798, too, and the bit for rate control is lost. Ours takes a bit rate above 1 as "on" | 5700 kbit/s instead of 500 | 500 |
| HEVC: the picture rate comes only from `HEVC_FRAME_RATE_RESOLUTION`, not from `VIDIOC_S_PARM`. Android does not set it, so the driver says one picture per second. Ours takes 1/1 as 30 | 6200 kbit/s instead of 400 | 399 |
| Flush while encoding: the interrupt handler starts the same context again, which clears the mark that the waiting task looks for | hangs, 15 of 30 | 0 of 30 |
| Going on after a drain (`V4L2_ENC_CMD_STOP`, then `START`): the firmware has finished the sequence and answers with error 13. The driver has to open a new instance | nothing comes any more | goes on with headers and a key picture |
| Decoder: after a drain all free buffers come back as "the last one". Also corrected in mainline Linux 7.5 | a video cannot be played again after its end | works, same pictures |
| Sleep while the codec works: only one of the interrupt paths tells the waiting suspend that the hardware is free, the others start the next job; waiting jobs are not started after waking up; and `MFC_CLOCK_OFF` is not cleared then. Tried with both firmwares | 1 of 6 tries good (`command:12 timed out`, `failed to resume: error -5`), then the kernel crashed | 6 of 6, also with ours |
| Several videos at once: all instances together get 256 MiB of addresses, less 32 MiB for the firmware. With four videos of up to 1080p one of them stops ("Error getting dmabuf scatterlist") | stops in some runs | 1 GiB: 21 of 21 runs right |
| `VIDIOC_G_SELECTION` reads the crop from registers that all instances share. Next to an H.264 video of 1920x1080 one of 1280x720 is reported as 1280x712 | wrong | right, all pictures as with one video |
| The buffer for reading the header again takes 3 MiB of contiguous memory for at most 64 KiB | fails if memory is short | as large as the header |
| All formats but H.264, VP8 and H.263: the driver takes the headers from the first buffer and never decodes the picture that is in the same buffer. Everything up to the next key picture is missing then. Not corrected; send the headers alone, as Android does | no picture until the next key picture | - |
| Answer 15 (one slice of several) is handled as if the picture were done; see above. Not corrected; ours never sends it | a stream with slices is broken | - |

The numbers of the profiles, the faults of VP8 and HEVC, the flush and the drain of the encoder, and the crop, are in mainline Linux as well (December 2026).


Not from the driver: if Android freezes the programs in the middle of a video, now and then one picture is lost (the data never reaches the driver). It also happens with `echo freezer > /sys/power/pm_test`, when no driver sleeps at all. `lab/sleepdrv.sh` tries all of this.

## Tests

| Tool | Use |
|---|---|
| `lab/mfcenc.c` | encodes on the device with any options, without the Linux driver |
| `lab/enctest.py LIST FIRMWARE...` | lists `lab/enc-*.txt`: compares the slices of two firmwares, decodes with FFmpeg, and compares FFmpeg's pictures with the encoder's own reconstruction |
| `lab/slicesize.py LIMIT FILE...` | sizes of the slices |
| `lab/ratetest.py LIST FIRMWARE...` | lists `lab/rate-*.txt`: rate, buffer, largest picture, PSNR, SSIM, and bits for the same quality |
| `lab/ndkenc.py LIST` | the whole path through Android's MediaCodec |
| `trace/erec.sh`, `sim/enc.sh` | record the original, and compare our register writes with it on the PC |

### Results

Fixed QP, against the original:

| Format | Tests | Same slices | Rest |
|---|---|---|---|
| H.264 | 42 | 34 | IDR pictures instead of I, meaning of the offsets, temporal layers |
| HEVC | 44 | 32 | length of the slice header, temporal layers, pictures of 32 pixels (the original hangs) |
| MPEG-4, H.263 | 34 | 24 | all have the same size; the time codes and levels differ |
| VP8 | 28 | - | other probabilities, same size and PSNR (0.00 %) |

H.264, HEVC and VP8: FFmpeg's pictures are the encoder's own reconstruction, bit by bit.

Rate control, bits for the same quality in relation to the original (negative is better), 4 sequences at 4 rates:

| Format | PSNR | SSIM |
|---|---|---|
| H.264, tight | -1.8 % | -1.6 % |
| H.264, loose | -2.6 % | -3.0 % |
| HEVC | -5.5 % | -7.2 % |
| VP8 | -5.4 % | -5.5 % |
| MPEG-4 | -2.8 % | -5.7 % |
| H.263 | -2.6 % | -6.9 % |

A recorded screen with much text at 250 to 500 kbit/s is the one case where ours is slightly worse in H.264 (+2.9 %, SSIM +0.6 %).

Through Android's MediaCodec (Android 17, unchanged driver, `lab/ndkenc.txt`), GOP size 0 as Android sets it:

| Test | Result |
|---|---|
| 352x288, 512 kbit/s, 300 pictures | 513 to 534 kbit/s in all five formats |
| the same, H.264 and HEVC at 300 kbit/s | 366 and 362 kbit/s with variable, 301 with constant bit rate (H.264). Given to the driver directly, the same rate gives 301. Android has a library that raises low rates (`libmediaformatshaper`), most likely it is that |
| 1280x720 with a key picture every second | 0 to 1 % from the wanted rate, key pictures in the right places (H.263: 352x288) |
| 1920x1080 | 85 to 93 pictures per second, within 1 % of the rate (H.264, HEVC, VP8, MPEG-4) |
| 1080x1920 | works (H.264, HEVC) |
| key picture on request, new bit rate while encoding | works in all formats |
| four encoders at the same time | works |
| two encoders and two decoders at the same time | works |
| `screenrecord` | works at 720x1280. 1200x1920 is above the limit in the ROM's list of codecs |
| flush, sleep | see [faults of the Linux driver](#faults-of-the-linux-driver) |
