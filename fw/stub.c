// SPDX-License-Identifier: MIT
// Answers the driver's start-up, open, close and sleep commands; decodes nothing yet
#include "mfc.h"

static void answer(u32 cmd)
{
	while (RISC2HOST_CMD)	/* the host clears it when it has seen the last one */
		;
	RISC2HOST_CMD = cmd;
	RISC2HOST_INT = 1;
}

int main(void)
{
	ERROR_CODE = 0;
	answer(R2H_FW_STATUS);
	for (;;) {
		u32 cmd;

		while (!HOST2RISC_INT)
			;
		HOST2RISC_INT = 0;
		cmd = HOST2RISC_CMD;
		HOST2RISC_CMD = 0;
		ERROR_CODE = 0;
		switch (cmd) {
		case H2R_SYS_INIT:
			FW_VERSION = 0x00261224;	/* yy mm dd */
			answer(R2H_SYS_INIT);
			break;
		case H2R_OPEN:
			RET_INSTANCE_ID = 0;
			answer(R2H_OPEN);
			break;
		case H2R_CLOSE:	answer(R2H_CLOSE); break;
		case H2R_SLEEP:	answer(R2H_SLEEP); break;
		case H2R_WAKEUP: answer(R2H_WAKEUP); break;
		case H2R_FLUSH:	answer(R2H_FLUSH); break;
		case H2R_ABORT:	answer(R2H_ABORT); break;
		case 0:		break;
		default:
			ERROR_CODE = 1;		/* not supported */
			answer(R2H_ERR);
		}
	}
}
