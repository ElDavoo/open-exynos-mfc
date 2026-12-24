# Samsung MFC v10 (Exynos 7870): registers seen by the firmware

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
