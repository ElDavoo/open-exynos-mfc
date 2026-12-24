// SPDX-License-Identifier: MIT
// Writes what the processor says about itself to the log area, then answers like the stub
#include "mfc.h"
#define LOG ((volatile u32 *)0x03000000)
#define MRC(n, crn, crm, op2) ({ u32 v; asm volatile("mrc p15, 0, %0, c" #crn ", c" #crm ", " #op2 : "=r"(v)); v; })
int main(void)
{
	u32 cpsr, i;

	LOG[0] = 0x4d464331;
	LOG[1] = MRC(0, 0, 0, 0);	/* processor */
	LOG[2] = MRC(0, 0, 0, 1);	/* caches */
	LOG[3] = MRC(0, 0, 0, 2);	/* tightly coupled memory */
	LOG[4] = MRC(0, 1, 0, 0);	/* control */
	asm volatile("mrs %0, cpsr" : "=r"(cpsr));
	LOG[5] = cpsr;
	for (i = 0; i < 0x40; i++)
		LOG[0x10 + i] = REG(4 * i);
	RISC2HOST_CMD = R2H_FW_STATUS;
	RISC2HOST_INT = 1;
	for (;;)
		;
}
