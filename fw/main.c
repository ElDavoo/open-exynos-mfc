// SPDX-License-Identifier: MIT
// Commands of the Linux driver
#include "hw.h"

static void answer(u32 cmd, int err)
{
	ERROR_CODE = err;
	HOST2RISC_CMD = 0;
	RISC2HOST_CMD = cmd;
	RISC2HOST_INT = 1;
	while (RISC2HOST_CMD)
		;
}

int main(void)
{
	u32 i;

	WR(0x0038, 0xaff);		/* interrupts, only their status is used */
	WR(0x10f0, 1);
	WR(0x0040, 1);
	answer(R2H_FW_STATUS, 0);
	for (;;) {
		u32 cmd;
		int err = 0;

		while (!HOST2RISC_INT)
			;
		HOST2RISC_INT = 0;
		cmd = HOST2RISC_CMD;
		switch (cmd) {
		case H2R_SYS_INIT:
			FW_VERSION = 0x00261224;	/* yy mm dd */
			answer(R2H_SYS_INIT, 0);
			break;
		case H2R_OPEN:
			i = CODEC_TYPE;
			RET_INSTANCE_ID = 0;
			err = i ? ERR_UNSUPPORTED : h264_open();
			answer(err ? R2H_ERR : R2H_OPEN, err);
			break;
		case H2R_SEQ_HEADER:
			err = h264_header();
			answer(err ? R2H_ERR : R2H_SEQ_DONE, err);
			break;
		case H2R_INIT_BUFS:
			err = h264_buffers();
			answer(err ? R2H_ERR : R2H_INIT_BUFS, err);
			break;
		case H2R_FRAME_START:
		case H2R_LAST_FRAME:
			err = h264_frame(cmd == H2R_LAST_FRAME);
			answer(err ? R2H_ERR : R2H_FRAME_DONE, err);
			break;
		case H2R_FLUSH:
			h264_flush();
			answer(R2H_FLUSH, 0);
			break;
		case H2R_CLOSE:
			h264_close();
			answer(R2H_CLOSE, 0);
			break;
		case H2R_SLEEP:	answer(R2H_SLEEP, 0); break;
		case H2R_WAKEUP: answer(R2H_WAKEUP, 0); break;
		case H2R_ABORT:	answer(R2H_ABORT, 0); break;
		case 0:		break;
		default:	answer(R2H_ERR, ERR_UNSUPPORTED);
		}
	}
}
