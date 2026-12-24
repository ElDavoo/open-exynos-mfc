# Samsung MFC v10 (Exynos 7870): hardware reference

Found by recording what the vendor's firmware writes for known videos and by comparing the pictures of our own firmware with FFmpeg's. Meanings marked (?) are guesses.

The control processor is an ARM946E-S. It sees the firmware buffer at address 0 and the registers at `0xc0000000`. It starts any firmware, there is no signature check.

| Block | Use |
|---|---|
| 0x0000 | interrupts: 0x38 enable, 0x2c status (bit 9: decoder), 0x30 clear |
| 0x1000 | control: 0x1030 start, 0x1038 status, 0x102c new picture, 0x1024/0x1028 first macroblock |
| 0x2000 | entropy decoder and motion vectors |
| 0x3000 | stream unit and bit reader |
| 0x6000 | output: 0x602c/0x6030 line lengths, 0x6038/0x603c picture |
| 0x8000 | residuals |
| 0x9000 | inter prediction and weights |
| 0xa000 | references: 0xa100 luma, 0xa180 chroma, 32 fixed places |
| 0xb000 | deblocking |
| 0xf000 | interface to the host, as in the Linux driver |

Most blocks start with the same registers: +0x08 profile, +0x0c and +0x10 size in macroblocks, +0x14 slice type, +0x18 field picture, +0x1c bottom field.

## Control processor

ARM946E-S. The first word of the firmware is its reset vector, the image is linked to address 0 and runs from the firmware buffer that the driver allocates; our stack ends at 0xff000. All other buffers appear at the addresses that the driver writes into the registers, in the same address space. The registers lie at 0xc0000000.

At the start: 0x0038 = 0xaff (interrupts; we only poll the status), 0x10f0 = 1, 0x0040 = 1, then tell the driver that the firmware runs (answer 12).

## Commands from the driver

The driver writes the command number to 0x1100 and 1 to 0x0044. The firmware clears 0x0044, reads the command, does it, and answers: error code to 0xf074, 0 to 0x1100, answer to 0x1104, 1 to 0x003c, then waits until the driver has cleared 0x1104. Numbers and parameters are those of the Linux driver (`s5p_mfc_cmd_v6.c`, `regs-mfc-v6.h` to `-v10.h`).

| Command | Answer | Work |
|---|---|---|
| 1 start | 1 | version to 0xf000 |
| 2 open | 2 | codec from 0xf00c, instance number to 0xf070 |
| 3 header | 3 | find the parameter sets; report the picture size and the buffers needed |
| 4 buffers | 4 | take the addresses of the picture buffers |
| 5 picture, 9 last picture | 13 | decode one picture, say which one to show |
| 6 close, 7 sleep, 8 wake up, 10 flush, 11 abort | the same number | |
| | 12 | the firmware runs |
| | 32 | error, with the code in 0xf074 |

Results of command 3: 0xf600/0xf604 size, 0xf61c/0xf620 cropping (right << 16 \| left, bottom << 16 \| top), 0xf0f0 number of picture buffers, 0xf0f4 and 0xf0f8 bytes of a luma and a chroma buffer (256 and 128 per macroblock, + 64), 0xf100 number and 0xf104 size of the motion vector buffers, 0xf108 bytes of the scratch buffer (we ask for 704 per macroblock column + 2176).

Results of command 5: 0xf608 what to show (0 decoded only, 1 decoded and show, 2 show only, 3 nothing left), 0xf60c/0xf610 its buffers, 0xf618 its type (1 I, 2 P, 3 B); 0xf644, 0xf648, 0xf64c, 0xf654 the same for the picture just decoded; 0xf664 bytes used.

## Reset and start of the decoder

Before a picture:

1. 0x1070 = 0xfee, wait until 0x7018 has read 0 five times (bus idle), 0x1070 = 0.
2. 0x303c = 0, 0x2f18 = 3, 0x3034 = 3, 0x9020 = 3, 0x1144 = 0, 0x1038 = 0, 0x1034 = 0, 0x10f0 = 1.
3. All control registers to 0 (list `core_zero` in `fw/pic.c`), 0x1058 = 0x10.
4. Order of the bytes in memory: 0x7100 and 0x7108 = 0x76543210, 0x7104 and 0x710c = 0xfedcba98.

For a slice: clear the interrupt (0x0030 = 0x200, then 0), 0x1144 = 0, 0x1038 = 0, **0x1030 = 1**. When the slice is done, bit 9 of 0x002c is set and, a moment later, 0x1038 is 1. Other values mean an error in the stream. All blocks work on the slice by themselves, from the entropy decoder to deblocking.

Memories for whole lines can partly be switched off for pictures of up to 1620 macroblocks: 0x20fc, 0x52cc, 0x5acc, 0x80fc, 0xb088, 0x6074 = 1 and 0xb084 = 0; for larger ones the opposite.

## Stream unit

| Register | Meaning |
|---|---|
| 0x3000, 0x3004, 0x3010 | first byte and end of the buffer (addresses), bytes of data |
| 0x3018, 0x301c | position of fetching (multiple of 16), position in the stream |
| 0x3034 | 3: start codes and emulation prevention bytes as in H.264 |
| 0x3040 | command: 1 load, 2 run, 8 search the next start code |
| 0x3044 | bit reader: 1 reset, 2 start; 0x311c = ready |
| 0x3048 | 1 reset, 2 start fetching (reads 0 when done); 0x3118 = ready |
| 0x3140 | bit 0: start code found, bit 1: end of the data |

Next NAL unit: 0x3140 = 0, 0x3040 = 8, wait for 0x3140, both to 0, read bytes until the 1 of the start code, then the header byte, then start the bit reader.

The entropy decoder reads ahead. After a slice, take 0x301c and set the stream unit back there: 0x3068 = 0x3064 = 0, 0x3048 = 1, 0, both positions to the multiple of 16 below, load, and read the few bytes left over.

## Bit reader

Reading takes bits: 0x3200 + 4n = u(n), 0x3500 ue(v), 0x3504 se(v), 0x302c more_rbsp_data(), 0x3050 the next raw byte.

## H.264

| Register | Meaning |
|---|---|
| 0x2020, 0x2028, 0x202c | row above; motion vectors of this picture; of the co-located picture |
| 0x2034 | QP |
| 0x2100, 0x2104, 0x2108 | MBAFF, reference picture, CABAC |
| 0x210c | cabac_init_idc |
| 0x211c, 0x6098, 0x9084, 0xb018 | chroma format, 0 for monochrome |
| 0x2120, 0x2124 (0xb024) | 8x8 transform, constrained intra prediction |
| 0x2128, 0x212c | number of references - 1 |
| 0x2130, 0x2134, 0x2138 | spatial direct prediction, direct_8x8_inference, frame_mbs_only |
| 0x213c, 0x2140, 0x2144 | co-located picture: two fields, the nearer field, long-term |
| 0x2148 | more than 16 picture buffers |
| 0x2150, 0x2154, 0x2158 | deblocking mode, 2 x alpha offset, 2 x beta offset |
| 0x2200, 0x2280 | reference lists: place, +0x20 for the bottom field |
| 0x2300 | map from references of the co-located picture to list 0 |
| 0x2400, 0x2480, 0x2500 | scale for temporal direct prediction |
| 0x8024 | scaling lists on |
| 0x8028, 0x6094 | chroma QP offsets, Cr in bits 5-9, Cb in bits 0-4 |
| 0x8100, 0x8200 | 8x8 scaling lists, intra and inter, in rows |
| 0x8300 + 0x40i | 4x4 scaling lists: Y intra, Y inter, Cb intra, Cr intra, Cb inter, Cr inter |
| 0x908c, 0x9090, 0x9094, 0x9100 | weighted prediction |

### Per picture

Profile (+0x08 of the blocks): 0 baseline, 1 main, 2 high. Field pictures have half the height in +0x10.

| Register | Value |
|---|---|
| 0x2020 | scratch buffer: 128 bytes per macroblock column |
| 0xb01c | scratch + 0x80 * columns + 0x80 |
| 0x6050 | scratch + 0xc0 * columns + 0x80 |
| 0x2028 | motion vector buffer of this picture |
| 0x6038, 0x603c, 0x602c, 0x6030 | output buffers, bytes per line |
| 0x6044, 0x6048 | 1, order of Cb and Cr |
| 0xa084, 0xa088 | bytes per line of the references |
| 0xa100 + 4n, 0xa180 + 4n, 0xa200 + 4n | luma, chroma of reference n, 0. All 32 must be valid addresses: fill unused ones with the current picture |
| 0x9030, 0x9034, 0xb0a0, 0xb0a4 | size in samples |
| 0x9050, 0x9054, 0x9058 | 0xffffffff, 0, place of this picture among the references |

### Per slice

Types and QP, lists (0x2200, 0x2280: place in bits 0-4, bottom field in bit 5), co-located picture, direct prediction, deblocking, weights; then 0x1024 and 0x1028 = first macroblock (column, row; in MBAFF the row counts single macroblocks), 0x102c = 1 only for the first slice of a picture, 0x2040 = 0x204c = 0, then start.

Explicit weights: 0x908c mode (0 none, 1 explicit, 2 implicit), 0x9090/0x9094 log2 denominators, 0x9100 + 0x100 list + 4n luma (weight in bits 0-7, offset in bits 8-15), 0x9180 + 0x100 list + 4n chroma. Implicit weights are written as explicit ones with denominator 5; for MBAFF there are further tables for the fields at 0x9200 and 0x9600.

## Not known yet

The blocks 0x5000 (four units 0x5000 to 0x5a00) and 0xc000, 0xe000 are reset with the others but not needed for H.264. They probably belong to the other formats and to the encoder. HEVC, VP8, MPEG-4, H.263 and encoding are still to be described.
