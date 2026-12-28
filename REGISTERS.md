# Samsung MFC v10 (Exynos 7870): hardware reference

How the video codec of this chip works, as far as we know it: enough to write a decoder firmware or a driver from this text. Found by recording what the vendor's firmware writes for known videos and by comparing the pictures of our own firmware with FFmpeg's. All five decoders in `fw/` use what is written here. Meanings marked (?) are guesses. Numbers are hexadecimal where they start with `0x`.

Contents: [blocks](#register-blocks), [processor](#control-processor), [host interface](#host-interface), [memory](#memory), [starting the core](#reset-and-start-of-the-core), [stream unit](#stream-unit), [bit reader](#bit-reader), [H.264](#h264), [HEVC](#hevc), [VP8](#vp8), [MPEG-4 and H.263](#mpeg-4-and-h263), [faults](#known-faults), [unknown](#not-known-yet).

## Register blocks

The registers are 32 bits wide. The host maps 64 KiB of them; the control processor sees them at `0xc0000000`. Buffers must not be there, seen from the address in 0x0054: if the firmware itself writes to one (the VP8 encoder writes headers that way), it hits the registers, the block hangs, and the host's next access is an asynchronous SError. All units took buffers anywhere in 1 GiB; the decoders for H.264, HEVC and VP8 also at the top of 4 GiB.

| Block | Use |
|---|---|
| 0x0000 | the processor: run, base address, interrupts |
| 0x1000 | control of the core: start, status, position in the picture |
| 0x2000 | entropy decoder, motion vectors, VP8 and MPEG-4 header values |
| 0x2f00 | DMA copy engine (our decoders only write 0x2f18 = 3 at reset) |
| 0x3000 | stream unit and bit reader; 0x3600 the same for VP8's headers (?) |
| 0x5000 | four units, 0x5000 to 0x5a00, not used for decoding |
| 0x6000 | output of pictures, loop filter values of VP8 |
| 0x7000 | memory bus |
| 0x8000 | residuals: inverse quantisation and transform |
| 0x9000 | inter prediction and weights |
| 0xa000 | reference pictures |
| 0xb000 | deblocking |
| 0xf000 | interface to the host, the numbers of the Linux driver |

The blocks of the core (0x1000, 0x2000, 0x6000, 0x8000, 0x9000, 0xb000) start with similar registers:

| Offset | Value |
|---|---|
| +0x00 | 0 |
| +0x04 | format of the video: 0 H.264, 1 MPEG-4 and H.263, 4 VP8, 6 HEVC. Also at 0x5004, 0x5204, 0x5404, 0x5604, 0x5804, 0x5a04, 0xc004 and 0xe028 |
| +0x08 | H.264 profile (0 baseline, 1 main, 2 high); VP8 version; MPEG-4 0, H.263 1 |
| +0x0c, +0x10 | size in macroblocks; HEVC: in coding tree blocks (not in all blocks, see there) |
| +0x14 | slice or picture type |
| +0x18, +0x1c | H.264: field picture, bottom field |

## Control processor

An ARM946E-S (ARMv5TE, no divide instruction). It starts any firmware, there is no signature check.

### Start

It sees the firmware buffer at its address 0. The first word is the reset vector, so the image is linked to address 0 and starts with the usual eight ARM vectors. Register 0x0054 holds the device address of that buffer. The processor's address of other memory is *device address - 0x0054*. The registers of the core and of the stream unit take device addresses, as the host writes them.

The host starts it like this (`s5p_mfc_init_hw()`, done the same way in `lab/`):

1. 0x0000 = 0 (processor stopped), clear 0x1100, 0x1104 and the registers from 0xf000 on.
2. 0x1070 = 0x1fff, then 0 (reset).
3. 0x0054 = address of the firmware buffer.
4. 0x0000 = 1 (run), 0x7120 = 0.
5. The firmware answers 12.

Before the processor is stopped or the clock is switched off: 0x7110 = 1 and wait for bit 1 (the bus is idle).

Our start code (`fw/start.S`): supervisor mode with IRQ and FIQ off (CPSR = 0xd3), stack at 0xff000, clear the BSS, set up protection unit and caches, call `main`. `main` writes 0x0038 = 0xaff (interrupt enable), 0x10f0 = 1, 0x0040 = 1 (?) and answers 12.

### Protection unit and caches

All through coprocessor 15, as in ARM's manual (DDI 0201).

| Step | Write |
|---|---|
| drop instruction and data cache | c7,c5,0 = 0; c7,c6,0 = 0 |
| region 0: 4 GiB from 0 | c6,c0,0 = 0x3f |
| region 1: 256 MiB from 0 | c6,c1,0 = 0x37 |
| regions 2 to 7 off | c6,c2..c7,0 = 0 |
| no write buffer: write-through | c3,c0,0 = 0 |
| data and instruction cache for region 1 only | c2,c0,0 = 2; c2,c0,1 = 2 |
| both regions read, write and execute | c5,c0,2 = 0x33; c5,c0,3 = 0x33 |
| switch on | c1,c0,0 \|= 0x1005 (protection unit, data cache, instruction cache) |

So firmware and instance memory are cached and written through, and the registers are not cached. When the host hands over new instance memory, drop the data cache (c7,c6,0 = 0).

### Interrupts

| Register | Meaning |
|---|---|
| 0x0038 | enable; we write 0xaff |
| 0x002c | status; bit 9: the core has finished |
| 0x0030 | clear: write the bits, then 0 |
| 0x003c | the firmware writes 1 to interrupt the host |
| 0x0044 | the host writes 1 to say that there is a command |

Our firmware keeps the processor's interrupts off and polls 0x0044 and 0x002c.

### Sleep

On command 7 the firmware saves what must survive, answers, and then **must stop all accesses to the bus**: the power goes off, and an access that is under way blocks the bus and crashes the whole device. We loop on *wait for interrupt* (c7,c0,4), a small loop that runs from the instruction cache.

After power returns the processor starts from the reset vector again, with the firmware buffer unchanged. It answers 12 as usual, and the host sends command 8. So the firmware tells a wake-up from a fresh start by a mark in memory that the start code does not clear.

## Host interface

### Commands

The host writes 0x1104 = 0, the command number to 0x1100 and 1 to 0x0044. The firmware clears 0x0044, does the command and answers: error code to 0xf074, 0 to 0x1100, answer to 0x1104, 1 to 0x003c. Then it waits until the host has cleared 0x1104. Numbers and parameters are those of the Linux driver (`s5p_mfc_cmd_v6.c`, `regs-mfc-v6.h` to `-v10.h`).

| Command | Answer | Work |
|---|---|---|
| 1 start | 1 | version to 0xf000 (ours: 0xyymmdd) |
| 2 open | 2 | codec from 0xf00c, instance memory from 0xf014, instance number to 0xf070 |
| 3 header | 3 | find the parameter sets; report the picture size and the buffers needed |
| 4 buffers | 4 | take the addresses of the picture buffers |
| 5 picture, 9 last picture | 13 | decode one picture, say which one to show |
| 6 close, 7 sleep, 8 wake up, 10 flush, 11 abort | the same number | |
| | 12 | the firmware runs |
| | 32 | error, with the code in 0xf074 |

Error codes: 1 not supported, 2 no such instance, 95 no sequence header, 124 incomplete picture, 140 timeout, 160 warning (the picture has errors).

Codec numbers in 0xf00c: 0 H.264, 3 MPEG-4, 4 DivX 3.11, 8 H.263, 13 MPEG-2 and MPEG-1, 14 VP8, 17 HEVC (decoders).

### Registers written by the host

| Register | Meaning |
|---|---|
| 0xf008 | instance number, before each command of an instance |
| 0xf00c | codec, for command 2 |
| 0xf014, 0xf018 | address and size of the device's (command 1) or instance's (command 2) memory |
| 0xf020 | pixel format; bit 0 goes to 0x6048 (order of Cb and Cr); 0 is NV12 |
| 0xf130, 0xf134 | number of picture buffers, of motion vector buffers |
| 0xf138, 0xf13c | bytes per line of luma and chroma |
| 0xf160 + 4n, 0xf260 + 4n | luma and chroma address of picture buffer n |
| 0xf460 + 4n | motion vector buffer n |
| 0xf560, 0xf564 | work memory ("scratch"): address and size |
| 0xf5b0, 0xf5b4 | stream buffer: address and size |
| 0xf5c0 | where the data starts in that buffer |
| 0xf5d0 | bytes of data; 0: no more data, show what waits |
| 0xf5bc | bit mask of the picture buffers the host allows to be written |

Our firmware does not read 0xf018 and 0xf564. The driver writes further registers (for example 0xf144 to 0xf150, 0xf5c4, 0xf5c8) that we do not need.

### Results of command 3 (header)

| Register | Meaning |
|---|---|
| 0xf600, 0xf604 | size |
| 0xf61c, 0xf620 | cropping: right << 16 \| left, bottom << 16 \| top |
| 0xf0f0 | number of picture buffers needed |
| 0xf0f4, 0xf0f8 | bytes of a luma and a chroma buffer |
| 0xf100, 0xf104 | number of motion vector buffers, and 1 |
| 0xf108 | bytes of work memory |
| 0xf664 | bytes of the stream used |

| Format | Pictures | Vector buffers | Luma, chroma bytes | 0xf600 x 0xf604 |
|---|---|---|---|---|
| H.264 | max(reference frames, reorder depth) + 2, at most 32 | 1 (Baseline), else min(16, max(references, 1)) + 1 | 256 and 128 per macroblock, + 64 | whole macroblocks, cropping apart |
| HEVC | min(32, DPB size + 1) | min(16, DPB size + 1) | size rounded up to 16, x 1 and x 1/2, + 64 | rounded up to 8, cropping apart |
| VP8 | 5 | 0 | 256 and 128 per macroblock, + 64 | the picture as shown |
| MPEG-4, H.263 | 5, 3 | 0 | 256 and 128 per macroblock, + 64 | the picture as shown |

The driver uses the cropping with H.264 only, so VP8 and MPEG-4 report the exact size and no cropping.

### Results of command 5 (picture)

| Register | Meaning |
|---|---|
| 0xf608 | bits 0-3: 0 decoded only, 1 decoded and show, 2 show only, 3 nothing left. 0x10, 0x20: the size changes (bigger, smaller) |
| 0xf60c, 0xf610 | buffers of the picture to show |
| 0xf618 | its type: 1 I, 2 P, 3 B |
| 0xf61c, 0xf620 | its cropping |
| 0xf644 | the picture just decoded: 1 there is one, 3 none |
| 0xf648, 0xf64c, 0xf654 | its buffers and type |
| 0xf664 | bytes of the stream used |

Only one picture can be shown per command. If more are due, answer "show only" with 0 bytes used, and the driver sends the same data again. If the driver sees less than all bytes used, it sends the rest again (a second picture in one buffer). With "size changes" nothing is decoded: the driver fetches the pictures that wait (data size 0), sends command 3 again and brings new buffers.

### Several instances

The hardware has one core and one stream unit. The driver sends one command at a time and names the instance in 0xf008, and the core is reset before every picture. So instances are purely a matter of firmware: ours keeps up to 16, swaps the state of a decoder into its instance memory when another instance of the same format has its turn, and keeps the parameter sets (H.264, HEVC) in instance memory at +0x10000. The driver gives 2 MB of instance memory for the H.264 and HEVC decoders and 20 KB for the others.

## Memory

- The codec reaches memory through an IOMMU. **Every address given to a block must be valid, also for references that are never used**: fill unused reference places with the current picture. See [faults](#known-faults).
- Order of the bytes (part of the reset): 0x7100 and 0x7108 = 0x76543210, 0x7104 and 0x710c = 0xfedcba98.
- Output and references are the same NV12 buffers: luma, and Cb and Cr interleaved, in lines. The host chooses the bytes per line (our test program: width rounded up to 16) and the addresses (it uses multiples of 4096).
- Motion vector buffers, as the host sizes them: H.264 (width / 16) x (height rounded to 32 / 16) x 64 + 512; HEVC (width / 64) x (height / 64) x 256 + 512, width and height rounded up to 64.
- The work memory is not only scratch: VP8 keeps probabilities and segment numbers there, MPEG-4 the motion vectors of the last reference. It belongs to the instance and must stay between pictures.
- Sizes up to 4096x2160 are tested (the height may go up to 8192), 8 bits per sample only.

### Line memories

The core has memories for whole lines of which a part can be switched off for small pictures (up to 1620 macroblocks): 0x20fc, 0x52cc, 0x5acc, 0x80fc, 0xb088, 0x6074 = 1 and 0xb084 = 0. For larger pictures the opposite. HEVC: the limit is width x height <= 1620 x 256 samples, and with tiles 0xb088 and 0x6074 are 1 (and 0xb084 is 0) for any size. **Change them only while the bus is idle** (0x7018 reads 0), otherwise the whole chip hangs.

## Reset and start of the core

Before a picture:

1. 0x1070 = 0xfee, wait until 0x7018 has read 0 five times in a row (bus idle), 0x1070 = 0.
2. 0x303c = 0, 0x2f18 = 3, 0x3034 = 3, 0x9020 = 3, 0x1144 = 0, 0x1038 = 0, 0x1034 = 0, 0x10f0 = 1.
3. 0 to: 0x1000 to 0x1030 (every fourth address), 0x1040, 0x1044, 0x1048, 0x1050, 0x105c, 0x10c0, 0x10c4, 0x10dc, 0x10e0, 0x10e4, 0x10f4, 0x1130, 0x7020, 0x7110, 0x7200, 0x7204. Then 0x1058 = 0x10.
4. The order of the bytes (above).
5. The format to all "+0x04" registers (table at the top), then 0 to 0x1000, 0x2000, 0x303c, 0x5000, 0x5400, 0x5600, 0x5800, 0x5a00, 0x6000, 0x8000, 0x9000, 0xb000, 0xc000, 0xe04c and 0xa000.

To decode a slice:

1. 0x0030 = 0x200, then 0; 0x1144 = 0; 0x1038 = 0; **0x1030 = 1**.
2. Wait for bit 9 of 0x002c, then for 0x1038, which becomes non-zero a moment later.
3. Clear the interrupt again, 0x1144 = 0, wait until 0x7018 is 0, 0x1038 = 0.

0x1038 = 1: done. Other values: an error in the stream. All blocks work on the slice by themselves, from the entropy decoder to deblocking.

| Register | Meaning |
|---|---|
| 0x1024, 0x1028 | first block: column, row |
| 0x102c | 1 at the first slice of a picture |
| 0x1030 | 1: start |
| 0x1038 | status |
| 0x1070 | reset of the blocks |
| 0x10b4 | the block that comes next: row << 16 \| column. Right for all formats, also after a fault. At the end of a HEVC tile it is the first block at the right of the tile, not the one that follows in the stream |
| 0x1130, 0x1134 | go on with the next row, a row is done (VP8 partitions) |
| 0x1140, 0x1144 | go on with the next tile; 3: a tile is done (HEVC) |
| 0x2034 | QP of the slice, packet or group |
| 0x2040, 0x204c | 0 before a start; 0x204c: number of skipped blocks to fill (MPEG-4) |

## Stream unit

It reads the stream buffer, finds start codes, takes out emulation prevention bytes and feeds the bit reader and the entropy decoder.

| Register | Meaning |
|---|---|
| 0x3000, 0x3004 | first byte and end of the buffer (addresses) |
| 0x3008, 0x300c | 0xffffffff |
| 0x3010 | bytes of data |
| 0x3018, 0x301c | position of fetching (multiple of 16), position in the stream; in bytes from the start |
| 0x3034 | 3: start codes and emulation prevention as in H.264 |
| 0x3038 | 1: take out the 03 of 00 00 03 |
| 0x303c | 0 |
| 0x3040 | command: 1 load, 2 run, 8 search the next start code |
| 0x3044 | bit reader: 1 reset, 2 start; 0x311c reads non-zero when it is ready |
| 0x3048 | 1 reset, 2 start fetching (reads 0 when done) |
| 0x304c | non-zero while the unit is busy |
| 0x3058 | kind: 0 H.264, HEVC and plain data, 1 H.263, 2 MPEG-4 |
| 0x305c | 1: data without start codes (VP8, H.263) |
| 0x3060, 0x3064, 0x3068, 0x306c | place and size in the unit's buffer of 16 entries |
| 0x3110 | bits read since the bit reader started |
| 0x3118 | non-zero when fetching is ready |
| 0x3124 | 0 |
| 0x3140 | bit 0: start code found, bit 1: end of the data |

**Open a stream:** 0x3124 = 0, 0x3048 = 1, 0x3060 = 0, 0x306c = 0x10, 0x3068 = 0, 0x3064 = 0, 0x3034 = 3, 0x303c = 0, then 0x3038, 0x3058 and 0x305c from this table, the addresses and the size, and *load*.

| Stream | 0x3038 | 0x3058 | 0x305c |
|---|---|---|---|
| H.264, HEVC | 1 | 0 | 0 |
| MPEG-4 | 0 | 2 | 0 |
| H.263 | 0 | 1 | 1 |
| VP8 | 0 | 0 | 1 |

**Load:** 0x3040 = 1, 0x3048 = 2, wait until 0x3048 reads 0, 0x3040 = 2, wait for 0x3118.

**Next start code:** 0x3140 = 0, 0x3040 = 8, wait for 0x3140, then 0x3140 = 0 and 0x3040 = 0. If bit 0 was set, read raw bytes (0x3050) up to the 01 of the start code, then the header byte, then start the bit reader (0x3044 = 1, 2). **The search does not stop at the end of the data** (0x3010): it looks through whole pieces of 16 bytes and also reports a start code behind the end, where a buffer that is used again still has an old picture. Reading 0x3050 there stops the ARM core for good, only a reset helps. So 0x301c + 4 must not be larger than the size of the data before the first byte is read (`lab/heads.py` makes test files for this). For H.263 (start code of 22 bits) the search stops after the first two bytes: read these two, start the bit reader, and the next 6 bits must be 0x20.

**Go to a byte:** 0x3068 = 0, 0x3064 = 0, 0x3048 = 1, then 0; 0x3018 and 0x301c = the multiple of 16 below; load; read the few bytes left over from 0x3050.

The entropy decoder reads ahead. After a slice, read 0x301c and go to that byte, then search the next start code.

**Several streams in turn** (VP8 partitions): the buffer of 16 entries is divided. For stream k of n: wait while 0x304c, 0x306c = 16 / n, 0x3060, 0x3068 and 0x3064 = k x 16 / n, then reset, go to the byte and start the bit reader. To switch, save and restore these registers, in this order (wait while 0x304c first): 0x301c, 0x3060, 0x3068, 0x3018, 0x3064, 0x3080, 0x3070, 0x3074, 0x3078, 0x307c, 0x3084, 0x3020, 0x3088, 0x308c, 0x3110, 0x30d0, 0x30d4, 0x30d8.

## Bit reader

Reading a register takes bits from the stream, so the processor needs no bit reader of its own.

| Register | Result |
|---|---|
| 0x3200 + 4n | the next n bits (1 to 32), u(n) |
| 0x3300 + 4n | the next n bits without taking them |
| 0x3500, 0x3504 | Exp-Golomb, unsigned ue(v) and signed se(v) |
| 0x302c | more_rbsp_data() |
| 0x3050 | the next raw byte (not through the bit reader) |
| 0x3110 | number of bits read |

### VP8: raw header and arithmetic (bool) decoder

The first bytes of a VP8 picture are not coded, the rest of the headers is. A second input at 0x3600 serves both. Open the stream unit as above, then:

1. 0x3600 = 1, wait until 0x3634 reads 0; 0x3624 = 0, 0x3620 = bytes of data, 0x3610 = address of the data; 0x3600 = 2, wait until 0x3634 reads 0.
2. 0x3608 = 0, 1, 2; wait for 0x3668.

| Register | Meaning |
|---|---|
| 0x3700 + 4n | the next n raw bits |
| 0x2980 | 1: start the bool decoder where the raw reader stands |
| 0x29f8 | write probability << 4 \| number of bits |
| 0x2994 | then read the value (RFC 6386 bool decoder; probability 128 for plain bits) |

## H.264

| Register | Meaning |
|---|---|
| 0x2020, 0x2028, 0x202c | row above (work memory); motion vectors of this picture; of the co-located picture (0 if not a B slice) |
| 0x2050 | 1: I slice |
| 0x2100, 0x2104, 0x2108 | MBAFF, reference picture, CABAC |
| 0x210c | cabac_init_idc |
| 0x211c, 0x6098, 0x9084, 0xb018 | chroma format, 0 for monochrome |
| 0x2120, 0x2124 (0xb024) | 8x8 transform, constrained intra prediction |
| 0x2128, 0x212c | number of references - 1, lists 0 and 1 |
| 0x2130, 0x2134, 0x2138 | spatial direct prediction, direct_8x8_inference, frame_mbs_only |
| 0x213c, 0x2140, 0x2144 | co-located picture: was coded as two fields, its bottom field is the nearer one, is long-term |
| 0x2148 | more than 16 picture buffers |
| 0x2150, 0x2154, 0x2158 | deblocking mode (disable_deblocking_filter_idc), 2 x alpha offset, 2 x beta offset (the div2 values of the stream x 2) |
| 0x2200 + 4i, 0x2280 + 4i | reference lists 0 and 1: place (0 to 31) in bits 0-4, bit 5 = bottom field |
| 0x2300 + 4k | k = 0 to 33: the index in list 0 of reference k of the co-located picture (0 if not there) |
| 0x2400, 0x2480, 0x2500 | scale factors for temporal direct prediction |
| 0x8024 | scaling lists on |
| 0x8028, 0x6094 | chroma QP offsets, Cr in bits 5-9, Cb in bits 0-4 |
| 0x8100, 0x8200 | 8x8 scaling lists, intra and inter, one value per register, row by row |
| 0x8300 + 0x40i | 4x4 scaling lists: Y intra, Y inter, Cb intra, Cr intra, Cb inter, Cr inter; row by row |
| 0x908c to 0x9094, 0x9100 on | weighted prediction |

### Per picture

Field pictures have half the height in +0x10 and in the size in samples. These also get the picture's structure:

| Register | Value |
|---|---|
| 0x1018, 0x101c, 0x1020 | field, bottom field, MBAFF |
| 0x2018, 0x201c | field, bottom field |
| 0x8018 | field |
| 0x9018, 0x901c, 0x9080 | field, bottom field, MBAFF |
| 0x601c, 0x6020, 0x6090 | field, bottom field, MBAFF |
| 0xb014 | MBAFF |

| Register | Value |
|---|---|
| 0x2020 | work memory: 128 bytes per macroblock column |
| 0xb01c | work memory + 0x80 x columns + 0x80 |
| 0x6050 | work memory + 0xc0 x columns + 0x80 |
| 0x2028 | motion vector buffer of this picture |
| 0x6038, 0x603c, 0x602c, 0x6030 | output: luma, chroma, bytes per line |
| 0x6044, 0x6048 | 1, order of Cb and Cr |
| 0xa084, 0xa088 | bytes per line of the references |
| 0xa100 + 4n, 0xa180 + 4n, 0xa200 + 4n | luma and chroma of reference place n (0 to 31), and 0. All 32 must be valid |
| 0x9030, 0x9034, 0xb0a0, 0xb0a4 | size in samples |
| 0xb00c, 0xb0a8 | size in macroblocks |
| 0x9050, 0x9054, 0x9058 | 0xffffffff, 0, place of this picture among the references |
| 0x10e0, 0x2024, 0x2030, 0x2180, 0x6028, 0x6034, 0x6040, 0x6054, 0x605c, 0xa000, 0xa00c, 0xa08c, 0xb000, 0xb004, 0xb020, 0xb038 | 0 |

Work memory needed: 704 per macroblock column + 2176 bytes (what we ask for; rounded up to 256).

A reference picture must keep the same place (0 to 31) as long as it is a reference: the core writes these numbers into the motion vector buffer, and temporal direct prediction of a later picture reads them back.

### Per slice

The type (0 I, 1 P, 2 B) goes to 0x1014, 0x2014, 0x2114, 0x6014, 0x8014, 0x9014 and 0xb010. Then QP, lists, co-located picture, direct prediction, deblocking and weights. 0x1024 and 0x1028 = first macroblock (column, row; in MBAFF the row counts single macroblocks), 0x102c = 1 only for the first slice of a picture, 0x2040 = 0x204c = 0, start.

**Temporal direct scales** (DistScaleFactor of the standard, 12 bits; 256 if the list 0 reference is long-term), one register per list 0 reference. Frames and fields: 0x2400. MBAFF: 0x2500 for frame macroblocks, 0x2400 and 0x2480 for top and bottom field macroblocks (with twice as many references).

**Explicit weights:** 0x908c mode (0 none, 1 explicit, 2 implicit), 0x9090 and 0x9094 log2 denominators of luma and chroma, 0x90a0 to 0x90ac = 0. 0x9100 + 0x100 list + 4n luma: weight in bits 0-7, offset in bits 8-15. 0x9180 + 0x100 list + 4n chroma: Cb in bits 0-15, Cr in bits 16-31, each the same way.

**Implicit weights:** 0x908c = 2, denominators 5. The table has another shape: one byte for each pair of references, holding 32 - (DistScaleFactor >> 2), or 0 (= 32 - 32) where the standard takes equal weights. Reference j of list 1 and reference i of list 0 are at byte 0x9100 + 0x20 j + i. For the field macroblocks of MBAFF there are further tables at 0x9200 (top) and 0x9600 (bottom). How the frame table of MBAFF goes on beyond 8 list 1 references, where it would reach 0x9200, is not clear.

## HEVC

Format 6. Sizes of the picture in blocks are in coding tree blocks (CTB). "log2" means the logarithm of a size in samples.

### Work memory

With w and h the picture size in samples and rows = (h + 63) / 64:

| Start (offset) | Bytes | Register | Holds (?) |
|---|---|---|---|
| 0 | 4w | 0x2020 | row above for the entropy decoder |
| A = 4w rounded up to 256 | 4w | 0xb01c | row above, samples |
| B = A + 4w | 256 x rows | 0x20b4 | column to the left of a tile, entropy decoder |
| C = B + 256 x rows | 32 x (w rounded up to 64) + 2048 | 0x6050 | loop filters, rows |
| D = C + 32 x ... + 2048 | 8192 x rows | 0x6130 | loop filters, columns at tile edges |

Total: D + 8192 x rows, rounded up to 256. **The second row (0xb01c) has to start at a multiple of 256**: otherwise the core overwrites a part of it and the prediction from above is wrong (seen with a width of 416). The later areas follow without gaps and need not be multiples of 256.

### Per picture

| Register | Value |
|---|---|
| 0x100c, 0x1010, 0x200c, 0x2010, 0x600c, 0x6010, 0xb00c, 0xb0a8 | size in CTBs |
| 0x2090, 0x2094; 0x9030, 0x9034; 0x6100, 0x6104 | size in samples |
| 0xb0a0, 0xb0a4 | size in samples, rounded up to whole CTBs |
| 0x2028, 0x202c | motion vectors of this picture, of the collocated one. **Write 0x202c for I slices too** (the same buffer): tiles read it, and an invalid address hangs the chip |
| 0x20b4, 0xb01c, 0x6050, 0x6130 | work memory, see above; 0x2020 as well |
| 0x2a00, 0x9b40, 0x8070, 0xb0ac, 0x6110 | log2 of the CTB size |
| 0x2a04, 0xb0b0 | log2 of the smallest coding block |
| 0x2a08, 0x2a0c | log2 of the largest and smallest transform block |
| 0x2a10, 0x2a14 | transform depth intra + 1, inter + 1 |
| 0x2a18, 0x2a1c | log2 of the largest and smallest PCM block |
| 0x2a20 | 1 |
| 0x2a30, 0x2a60 | PCM enabled; loop filter over PCM blocks (not of the flag that disables it) |
| 0x2a68 | PCM bits: chroma << 4 \| luma; 0x88 without PCM |
| 0x2a74 | asymmetric motion partitions |
| 0xb0b4 | strong intra smoothing |
| 0x20bc, 0x20c0, 0x9cd4, 0x9cd8, 0x80f4, 0x80f8, 0xb0d8, 0xb0dc, 0x6108, 0x610c | 8 (bits per sample of luma and chroma ?) |
| 0x9050, 0x9054 | 0xffff, 0 |
| 0xa100 + 4n, 0xa180 + 4n | luma and chroma of reference place n (0 to 15); unused: the current picture |
| 0xa300 + 4n, 0xa380 + 4n | 0 |
| 0xa084, 0xa088; 0x602c, 0x6030 | bytes per line |
| 0x6038, 0x603c, 0x6044, 0x6048 | output: luma, chroma, 1, order of Cb and Cr |
| 0x1048, 0x2024, 0x2030, 0x20b8, 0xb020, 0xa00c, 0xa0a8, 0xa0ac, 0x6028, 0x6054, 0x6134, 0x6160 to 0x616c, 0x6170 | 0 |

### Per slice

Slice type t: 0 I, 1 P, 2 B (the stream has 2 - t).

| Register | Value |
|---|---|
| 0x1014, 0x2a40, 0x9014 | t |
| 0x2a44 | CABAC table: t, or 3 - t for P and B with cabac_init_flag |
| 0x2034 | slice QP |
| 0x2a24, 0x2a28, 0x2a2c | entropy coding sync (wavefront), transform skip, transquant bypass |
| 0x2a34, 0x2a38 | sign data hiding, parallel merge level |
| 0x2a3c | dependent slice segment |
| 0x2a48, 0x2a4c | CU QP delta enabled, its depth |
| 0x2a50, 0xb024 | constrained intra prediction |
| 0x2a54 | deblocking off |
| 0x2a58, 0x2a5c | loop filter across slices, across tiles |
| 0x2a64 | SAO: 1 luma, \| 6 chroma |
| 0x2a6c, 0x2a70 | number of references - 1, lists 0 and 1 |
| 0x2a78 | maximum number of merge candidates |
| 0x2a7c, 0x2a80, 0x2a84 | mvd_l1_zero, temporal motion vector prediction, collocated picture from list 1 |
| 0x20a0, 0xb0b8, 0x6140 | tiles |
| 0x6120 | chroma QP offsets of the picture parameter set: Cr << 5 \| Cb, 5 bits each |
| 0x8074 | the same with the slice's offsets added |
| 0x6124, 0x6128 | beta_offset_div2, tc_offset_div2 |
| 0x8078 | scaling lists on |
| 0x1024, 0x1028 | first CTB of the slice: column, row |
| 0x102c | 1 at the first slice of a picture |
| 0x7020, 0xa000, 0x2040, 0x204c | 0 |

For P and B slices:

| Register | Value |
|---|---|
| 0x2c00 + 0x40l + 4i | place of reference i of list l |
| 0x2c80 + 4 x place | POC of this picture - POC of that reference, clipped to -128..127 |
| 0x2a88 | bit mask of the places that hold long-term references |
| 0x2a8c | 1 if no reference comes after this picture in output order |
| 0x202c, 0x9058 | motion vectors and place of the collocated picture |

Weighted prediction: 0x9b44 = 1 if this slice uses it. Then 0x9b48 and 0x9b4c = log2 denominators of luma and chroma, and 0x9b54 + 0xc0 list + 0x40 component + 4i = offset << 16 \| weight (component 0 Y, 1 Cb, 2 Cr; the full weight and the final offset).

### Scaling lists

DC values: 0x807c + 4i for the six 16x16 matrices (matrixId 0 to 5), 0x8094 and 0x8098 for 32x32 intra and inter.

The matrices follow from 0x8500 on, **column by column**, four values per register with the first one in bits 31-24 (in the stream they come in the diagonal scan). Matrices of 16x16 and 32x32 are the 8x8 ones that are sent.

| Registers | Matrices |
|---|---|
| 0x8500 | 4x4: Y intra, Y inter |
| 0x8520 | 8x8: Y intra, Y inter |
| 0x85a0 | 16x16: Y intra, Y inter |
| 0x8620 | 32x32: intra, inter |
| 0x86a0 | 4x4: Cb intra, Cr intra, Cb inter, Cr inter |
| 0x86e0 | 8x8: the same four |
| 0x87e0 to 0x88df | 16x16: the same four |

### Tiles

The limits of the current tile, in CTBs, **ends exclusive**, in three places:

| Block | Column start, row start, column end, row end |
|---|---|
| entropy decoder | 0x20a4, 0x20a8, 0x20ac, 0x20b0 |
| deblocking | 0xb0bc, 0xb0c4, 0xb0c0, 0xb0c8 |
| output | 0x6144, 0x6148, 0x614c, 0x6150 |

A slice may run over several tiles (their number less one is the slice header's number of entry points, without wavefront). The core stops after each tile: 0x1144 reads 3 instead of a status in 0x1038. Then write the limits of the next tile, 0x6074 = 1, 0xb088 = 1, 0xb084 = 0, 0x1024 and 0x1028 = its first CTB, 0x2040 = 0x204c = 0, 0x1144 = 0, 0x1038 = 0, wait for 0x311c, **0x1140 = 1**, and wait again. Tiles together with wavefront are left to the core.

## VP8

Format 4. The processor reads the picture header with the raw reader and the bool decoder; the core takes over the coefficients and macroblock modes, and it keeps the probability tables.

### Work memory

w and h in macroblocks.

| Offset | Bytes | Register | Holds |
|---|---|---|---|
| 0 | 32w + 32 | 0x2020 | row above |
| S = 32w + 32 | 128h | 0x2954 | segment numbers, 128 bytes per macroblock row |
| P = S + 128h | 2048 | 0x2960 | probability tables |
| F = P + 2048 | 32w | 0xb01c | filter, rows |
| L = F + 32w | 512w + 2048 | 0x6050 | loop filter lines |

Total rounded up to 256.

### Probability tables

The saved tables lie in the work memory (0x2960, 0x2964 = 0); the hardware has a working copy.

| Register | Meaning |
|---|---|
| 0x2968 | 1: load the default tables (key picture) |
| 0x296c, 0x2970 | direction (0 load, 1 store) and go (1); wait for 0x2974 |
| 0x2998 | 1: the hardware reads the coefficient probability updates from the stream itself; wait for 0x299c |
| 0x29a0, 0x29a4, 0x29a8 | write one probability: table, index, value |

| Table | Holds | Index |
|---|---|---|
| 1 | segment tree (3) | 0 to 2 |
| 2 | prob_skip_false | - |
| 7, 8 | luma modes (4), chroma modes (3) | 0 on |
| 10 | motion vectors | component << 5 \| 0 to 18 |
| 11, 12, 13 | prob_intra, prob_last, prob_gf | - |

Without refresh_entropy_probs the changes are for one picture only: store the tables (0x296c = 1) before the updates are read, so that the next picture loads the old ones. With it, store after. The mode and motion vector probabilities must be kept by the firmware in the same way.

### Per picture

In this order:

1. Header: 0x2000 = 0, 0x2004 = 4, 0x2960, 0x2964, 0x2980 = 1, then decode the header as in RFC 6386.
2. Blocks 0x1000, 0x2000, 0x6000, 0x8000, 0x9000: +0 = 0, +4 = 4, +8 = version (0 to 3), +0xc and +0x10 = size in macroblocks, +0x14 = 1 for an inter picture. Line memories.

| Register | Value |
|---|---|
| 0x2020, 0x2954, 0x2960, 0xb01c, 0x6050 | work memory, see above |
| 0xb00c, 0xb0a8 | size in macroblocks |
| 0xb0a0, 0xb0a4, 0x9030, 0x9034 | size in samples, whole macroblocks |
| 0x9038 | 1 (quarter pixel vectors ?) |
| 0x9050, 0x9054 | 0xffffffff, 0 |
| 0xa084, 0xa088, 0x602c, 0x6030 | bytes per line |
| 0x6038, 0x603c, 0x6044, 0x6048 | output: luma, chroma, 1, order of Cb and Cr |
| 0xa100 + 4n, 0xa180 + 4n | n = 0 to 3: current picture, last, golden, alternate. Key picture: all the current one |
| 0x102c | 1 |
| 0x2024, 0x2958, 0x2964, 0xb020, 0xa00c, 0x6028, 0x6054 | 0 |

3. The values of the header:

| Register | Value |
|---|---|
| 0x2900, 0x295c | 1: key picture |
| 0x2904, 0x2908 | version; log2 of the number of partitions |
| 0x290c, 0x2910, 0x2914 | segment map is updated, segmentation enabled, segment values are absolute |
| 0x2918 | mb_no_coeff_skip |
| 0x2920, 0x2924, 0x2928 | sign bias: last (0), golden, alternate. Golden is untested |
| 0x292c | base quantiser index |
| 0x2930 + 4i | the five quantiser deltas, in the order of the header, signed |
| 0x2944 + 4i | quantiser of the four segments |
| 0x29fc | 0x800 |
| 0x60a0, 0x60a4 | segmentation enabled, values absolute |
| 0x60a8, 0x60ac, 0x60b0, 0x60b4 | loop filter type, level, sharpness, adjustments on |
| 0x60b8, 0x60bc, 0x60c0 | four signed bytes, first in bits 0-7: filter level of the segments; adjustments by reference; by mode |

### Partitions

The data of the first partition of coefficients is where the entropy decoder starts: byte 10 (key picture) or 3, plus the size of the first part. With n > 1 partitions, the table of 3 x (n - 1) bytes of sizes comes first (read it with u(8)). Set up stream 0 of n as under [stream unit](#stream-unit), 0x2040 = 0x204c = 0x1134 = 0, and start the core.

With n = 1 it runs through. With more, rows of macroblocks take turns: after each row but the last, 0x1134 becomes non-zero. Save the state of the stream unit, set up or restore the next partition (row modulo n), 0x1134 = 0, **0x1130 = 1**. At the end wait as for any slice.

## MPEG-4 and H.263

Format 1; +0x08 of the blocks = 1 for H.263. The processor reads the headers, the core takes **one video packet, group of blocks or slice at a time** and leaves the bit reader behind it. Macroblock data, data partitioning, reversible VLC and the markers inside B pictures are the core's business.

### Work memory

w and h in macroblocks. H.263 has only the last three areas.

| Offset | Bytes | Register | Holds |
|---|---|---|---|
| 0 | (h + 2) x 4096 | 0x2028, 0x202c | motion vectors of the last reference, for direct mode |
| + | 0x101e00 | 0x2610 | the partitions of a packet (data partitioning) |
| + | 16w + 16 | 0x2020 | row above |
| + | 64w | 0x801c | coefficients of the row above |
| + | 512w + 2048 | 0x6050 | loop filter lines |

Total rounded up to 256.

### Per picture

Blocks 0x1000, 0x2000, 0x6000, 0x8000, 0x9000: +0 = 0, +4 = 1, +8 = H.263, +0xc and +0x10 = size in macroblocks, +0x14 = type (0 I, 1 P, 2 B; a sprite picture counts as P), +0x18 = 0; 0x201c, 0x601c and 0x901c = 0. Line memories. 0x2050 = 1 for an I picture.

0 to 0x2600 up to 0x26bc, **except** 0x266c, 0x2678, 0x267c, 0x2698, 0x269c and 0x26bc: the core keeps something there that direct mode needs. Then:

| Register | Value |
|---|---|
| 0x2600 | picture type: 0 I, 1 P, 2 B, 3 S (sprite) |
| 0x2624 | 1 (H.263), forward fcode (MPEG-4) |

H.263 only:

| Register | Value |
|---|---|
| 0x26a0 | the picture has PLUSPTYPE |
| 0x26a4, 0x26a8, 0x26ac | annex D (unrestricted vectors), I (advanced intra), T (modified quantisation) |
| 0x26b0, 0x26b4, 0x26b8 | annex F (advanced prediction), J (deblocking), K (slices) |

MPEG-4 only:

| Register | Value |
|---|---|
| 0x2604, 0x803c | intra_dc_vlc_thr |
| 0x2608, 0x260c | data partitioned, reversible VLC |
| 0x2610 | work memory for the partitions |
| 0x2618 | resync markers are off |
| 0x261c | length of the resync marker - 17. The length is 17 (I), 16 + fcode (P, S), max(18, 16 + the larger fcode) (B) |
| 0x2620, 0x9038 | quarter pixel |
| 0x2624, 0x2628 | forward and backward fcode |
| 0x262c to 0x2640 | time fractions of B pictures, see below |
| 0x2644 | type of the last reference picture |
| 0x2648, 0x264c | interlaced; top field first (1 if not interlaced) |
| 0x2650, 0x2658 | global motion compensation |
| 0x2654 | sprite warping accuracy |
| 0x265c | motion of the whole picture in half pixels: x (15 bits) << 16 \| y (15 bits). The core reads it again for every macroblock: written during decoding, it takes effect from the block in 0x10b4 on. Our firmware follows a turning or growing picture that way (against one motion for the whole picture: 39.0 to 42.4 dB, and 29.8 to 39.8). Writing the motion of the block one or two further on is worse by 0.2 and 0.3 dB |
| 0x2668 | bits of a macroblock number |

For both:

| Register | Value |
|---|---|
| 0x801c | work memory, coefficients |
| 0x8030, 0x8034 | alternate vertical scan; quant_type (1: matrices) |
| 0x8044, 0x8048 | annex I, annex T |
| 0x8100 + 4i, 0x8200 + 4i | MPEG-4: intra and inter matrix, row by row (the standard ones if the stream has none) |
| 0x903c, 0x9044, 0x9058 | rounding control; 1 for MPEG-4; 1 for MPEG-4 |
| 0x6098 | 1 for MPEG-4 |
| 0x6058 | annex J |
| 0x9030, 0x9034 | size in samples, whole macroblocks |
| 0x9050, 0x9054 | 0xffffffff, 0 |
| 0xa084, 0xa088, 0x602c, 0x6030 | bytes per line |
| 0xa100 + 4i, 0xa180 + 4i, 0xa200 + 4i | i = 0, 1: see below; 0xa200: 0 |
| 0x6038, 0x603c, 0x6044, 0x6048 | output: luma, chroma, 1, order of Cb and Cr |
| 0x102c | 1 |
| 0x2024, 0x2030, 0x8020, 0x8038, 0x9040, 0x90b0, 0xa00c, 0xa08c, 0x6020, 0x6028, 0x6034, 0x6040, 0x6054, 0x605c, 0x60d0, 0x6114 | 0 |

References: a B picture has the past one in place 0 and the future one in place 1. A P picture has the last one in place 0 (and the one before in place 1). An I picture, or a missing reference: the current picture.

**Time fractions.** With d = time of the future reference - time of the past one and b = time of the B picture - time of the past one (both doubled if interlaced), the registers 0x262c to 0x2640 take b/d, (b+1)/(d+1), (b-1)/(d-1), (b-d)/d, (b-d)/(d+1), (b-d)/(d-1). They are 10 bit values with 8 bits of fraction, negative ones in two's complement. The core multiplies the vectors with them and drops the rest, so **round the magnitude up**: with 85/256 for 1/3 a vector of 3 becomes 0. Rounded up, B pictures reach about 70 dB against FFmpeg; rounded down, as Samsung's firmware does, about 50 dB.

**Global motion.** The core can only move the picture as a whole. That is exact with one warping point. With two or three we give it the motion of the centre of the picture (first point + half of the sum of the others); Samsung's firmware takes the first point.

### Per packet, group or slice

0x10e0 = 0, 0x1024 and 0x1028 = first macroblock (column, row), 0x2034 = quantiser, 0x2040 = 0x204c = 0, start.

Then 0x10b4 holds the macroblock that comes next. Read the next header with the bit reader (0x3300 + 4n to look for a marker). In a B picture the core has usually taken the resync marker already: then the bit position (0x3110 modulo 8) equals the marker length modulo 8.

**Filling.** At the end of a packet a B picture leaves out the macroblocks that the following reference picture skipped; the stream has no bits for them. Set 0x1024 and 0x1028 to the block from 0x10b4, 0x204c = number of blocks to fill, start, then 0x204c = 0. The core takes them from the reference. The same works for lost data.

### DivX 3.11

The core of MPEG-4 with 2 in 0x1008, 0x2008, 0x8008, 0x9008 and 0x6008, otherwise the registers of an MPEG-4 picture without packets, quarter pixels or matrices. The stream unit is opened as raw (0x305c = 1). The size comes from the host in 0xf0bc and 0xf0c0.

| Register | Value |
|---|---|
| 0x2680 | DC table |
| 0x2684, 0x2688 | table for luma, for chroma (P: the same): 0, 1, 3 for the codes 0, 10, 11 |
| 0x268c | motion vector table |
| 0x2690 | macroblocks can be skipped |
| 0x2694 | 0 (prediction across intra blocks, of WMV1?) |

### H.263 annex F

Four vectors per macroblock work in the core. The overlapped motion compensation that belongs to it does not, and in the vendor's firmware it is simply missing: its pictures drift away, 41 dB in the first and 34 dB in the
fifth P picture of a video with FFmpeg's option `mv4`. Two ways do not work:

1. A switch in the hardware: all registers that could be one (0x2648 to 0x26fc, 0x9000 to 0x91fc, 0x9b00 to 0x9b80) were set to 1, partly 2 and 3, with a video that uses it. Nothing comes closer to the right pictures.
2. The vectors from memory. The core writes them to 0x2028 only if 0x2008 is not 1, that is, not in H.263. No other register from 0x2030 to 0x20fc, 0x2600 to 0x26fc, 0x8004 to 0x8080 and 0x9004 to 0x9100 changes that.

What works: **the core as a measuring instrument.** Such a picture is decoded three times more, with references made by the firmware, which lie in the work memory:

| Reference | What comes out |
|---|---|
| grey (128) all over | 128 + what was sent for the picture, the residual |
| brightness = 2 x column | the residual + where the block was read from, in half pixels across |
| brightness = 2 x row | the same downwards |

The differences are the vectors of all blocks (a block that is the same in all three has none, it is an intra block), whatever annexes were used to code them, and no code table is needed for that. Points that were cut off at 0 or 255
do not count; beyond the edge of the picture the brightness does not change any more, so two points beside each other have to agree. Then the ARM core mixes the predictions (tables F.2 to F.4) and corrects the
finished picture, before the next one refers to it. The three passes take 1.4 ms at 352x288, the mixing up to 20 ms when nearly every block moves in another way. It would be twice as slow without the cache: the
protection unit has regions to spare, and three of 8 MiB around the pictures are cached while it lasts (`cache_also()` in `fw/start.S`).

Checked with FFmpeg's encoder, which tells the error of its own reconstruction: 39.86 dB in the first P picture, the same as here; FFmpeg's decoder comes to 39.84, as it guesses the vector of the macroblock on the right.
Not done together with annex J (the filter of the core comes after the prediction).

FFmpeg writes one marker too many into the slice headers of annex K if the picture has exactly 1584 macroblocks (704x576). The vendor's firmware stops there after the first slice; ours accepts both forms.

## MPEG-2 and MPEG-1

Core mode 2. The core takes one slice at a time and needs no work memory and no vector buffers. The stream unit is opened with 0x3038, 0x3058 and 0x305c = 0. The bit reader finds the start codes; the slice header is read up to the first macroblock, whose address increment stays in the stream.

Per picture (or field), besides mode, size, type and addresses as in MPEG-4:

| Register | Value |
|---|---|
| 0x1008, 0x2008, 0x8008, 0x9008, 0x6008 | 1: MPEG-1 |
| 0x1010 and its copies, 0x9034 | rows of macroblocks and lines of the field, if it is one |
| 0x1014 and its copies | 0 I, 1 P, 2 B |
| 0x1018, 0x2018, 0x8018, 0x9018, 0x601c | 1: a field picture |
| 0x101c, 0x201c, 0x901c, 0x6020 | 1: the bottom field |
| 0x2050 | I picture |
| 0x2700 | frame_pred_frame_dct (1 in MPEG-1) |
| 0x2704 | concealment_motion_vectors |
| 0x2708 | intra_vlc_format |
| 0x270c | top_field_first |
| 0x2710 | whole pixel vectors of MPEG-1: bit 0 forward, bit 1 backward |
| 0x2714 | f_code: forward horizontal, forward vertical << 4, backward horizontal << 8, backward vertical << 12 |
| 0x8050 | alternate_scan |
| 0x8054 | intra_dc_precision |
| 0x8058 | q_scale_type |
| 0x8100, 0x8200 | 64 values each: intra and inter matrix, row by row |
| 0x9044, 0x9048, 0x904c, 0x9058 | 1, 2, 3, 1 |
| 0xa100, 0xa104 | luma of the past and the future frame, for references to top fields |
| 0xa108, 0xa10c | the same for references to bottom fields. In the second field of a P picture the opposite field is in the picture itself |
| 0xa180 to 0xa18c | chroma, in the same order |

Addresses and line lengths are those of the frame, also for a field.

Per slice: 0x1024 the column and 0x1028 the row of its first macroblock (the core does not take the column from the stream), 0x2034 quantiser_scale_code.

## Lost data

- Damaged data can stop the core for good. It shows: 0x10b4 does not change any more. 20 ms are far more than a macroblock ever needs.
- After the reset the core can go on with the next slice (H.264, HEVC). The last two blocks before are lost, and the last two or three lines of those above.
- HEVC: a picture can only begin in the first row. Anywhere else the core does one block and waits for the row above (0x1074 = 5, 0x10e8 = 1). To go on in row n, give it the rest as a picture of its own: sizes smaller by n rows, all picture and vector addresses further by n rows, 0x1028 counted from there.
- The copy engine (see [ENCODER.md](ENCODER.md)) can fill in what is missing: pictures lie in memory line by line.
- The reset 0x1070 = 0xffe, one bit more than 0xfee, hangs the whole chip. So does reading unknown registers in 0x3000 and 0x7000.

## Known faults

Of the hardware:

- An access to an address that the IOMMU does not map stops the codec in the middle of a transfer, and the next access to its registers hangs the whole chip.
- Switching the line memories while the bus is busy hangs the chip.
- HEVC with tiles reads 0x202c even in I slices.
- A bus access of the processor while the power goes off for sleep crashes the device.
- An access to the registers without the clock is a bus error.
- MPEG-4: direct mode in B pictures with several video packets gives wrong blocks. The same happens with Samsung's firmware.
- MPEG-4: the chroma of interlaced field motion is rounded differently from the reference: like FFmpeg with `-bug hpel_chroma`.

Of the Linux driver `s5p-mfc` (they happen with any firmware):

- After sleep `MFC_CLOCK_OFF` has to be set to 0 again behind `RISC_ON`, as at the first start; without it the codec may not answer (`command:12 timed out`, "Failed to reset MFCV8"), and a later reset ends in a kernel panic (SError in `s5p_mfc_release` -> `s5p_mfc_reset`). Corrected, see [ENCODER.md](ENCODER.md#faults-of-the-linux-driver).

## Not known yet

- The units 0x5000 to 0x5a00 and the blocks 0xc000 and 0xe000 get the format and are cleared with the others, but decoding does not need them. They probably belong to the encoder.
- Encoding is not described here.
- 10 bit video: not supported by our firmware, and whether this core can do it is not known.
