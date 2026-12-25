/* SPDX-License-Identifier: MIT */
/*
 * Open firmware for the Samsung MFC v10 video codec (Exynos 7870)
 *
 * The codec's control processor is a small ARM core. It sees the firmware
 * buffer at address 0 and the registers that the host maps at 0xc0000000.
 * The register addresses and command numbers are the interface that the Linux driver uses
 * (drivers/media/platform/samsung/s5p-mfc/regs-mfc-v6.h and later).
 */
#ifndef MFC_H
#define MFC_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#define REG(off)		(*(volatile u32 *)(0xc0000000u + (off)))

#define RISC2HOST_INT		REG(0x003c)
#define HOST2RISC_INT		REG(0x0044)
#define HOST2RISC_CMD		REG(0x1100)
#define RISC2HOST_CMD		REG(0x1104)
#define RISC_BASE		REG(0x0054)	/* where the processor's address 0 lies */
#define FW_VERSION		REG(0xf000)
#define CONTEXT_ADDR		REG(0xf014)	/* memory of the instance */
#define INSTANCE_ID		REG(0xf008)
#define CODEC_TYPE		REG(0xf00c)
#define RET_INSTANCE_ID		REG(0xf070)
#define ERROR_CODE		REG(0xf074)

enum h2r { H2R_SYS_INIT = 1, H2R_OPEN = 2, H2R_SEQ_HEADER = 3, H2R_INIT_BUFS = 4,
	   H2R_FRAME_START = 5, H2R_CLOSE = 6, H2R_SLEEP = 7, H2R_WAKEUP = 8,
	   H2R_LAST_FRAME = 9, H2R_FLUSH = 10, H2R_ABORT = 11 };
enum r2h { R2H_SYS_INIT = 1, R2H_OPEN = 2, R2H_SEQ_DONE = 3, R2H_INIT_BUFS = 4, R2H_CLOSE = 6,
	   R2H_SLEEP = 7, R2H_WAKEUP = 8, R2H_COMPLETE_SEQ = 9, R2H_FLUSH = 10, R2H_ABORT = 11,
	   R2H_FW_STATUS = 12, R2H_FRAME_DONE = 13, R2H_ERR = 32 };

#endif
