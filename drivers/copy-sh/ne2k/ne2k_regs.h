#ifndef NE2K_REGS_H
#define NE2K_REGS_H

#define NE2K_CR       0x00
#define NE2K_PSTART   0x01
#define NE2K_PSTOP    0x02
#define NE2K_BNRY     0x03
#define NE2K_TPSR     0x04
#define NE2K_TBCR0    0x05
#define NE2K_TBCR1    0x06
#define NE2K_ISR      0x07
#define NE2K_RSAR0    0x08
#define NE2K_RSAR1    0x09
#define NE2K_RBCR0    0x0A
#define NE2K_RBCR1    0x0B
#define NE2K_RCR      0x0C
#define NE2K_TCR      0x0D
#define NE2K_DCR      0x0E
#define NE2K_IMR      0x0F

#define NE2K_PAR0     0x01
#define NE2K_CURR     0x07
#define NE2K_MAR0     0x08

#define NE2K_CR_STOP  0x01
#define NE2K_CR_START 0x02
#define NE2K_CR_TXP   0x04
#define NE2K_CR_RD0   0x08
#define NE2K_CR_RD1   0x10
#define NE2K_CR_RD2   0x20
#define NE2K_CR_PAGE0 0x00
#define NE2K_CR_PAGE1 0x40
#define NE2K_CR_PAGE2 0x80
#define NE2K_CR_PAGE3 0xC0

#define NE2K_ISR_PRX  0x01
#define NE2K_ISR_PTX  0x02
#define NE2K_ISR_RXE  0x04
#define NE2K_ISR_TXE  0x08
#define NE2K_ISR_OVW  0x10
#define NE2K_ISR_CNT  0x20
#define NE2K_ISR_RDC  0x40
#define NE2K_ISR_RST  0x80

#define NE2K_RCR_SEP  0x01
#define NE2K_RCR_AR   0x02
#define NE2K_RCR_AB   0x04
#define NE2K_RCR_AM   0x08
#define NE2K_RCR_PRO  0x10
#define NE2K_RCR_MON  0x20

#define NE2K_TCR_LB0  0x02
#define NE2K_TCR_LB1  0x04
#define NE2K_TCR_LB_NORMAL 0x00

#define NE2K_DCR_WTS  0x01
#define NE2K_DCR_BOS  0x02
#define NE2K_DCR_LAS  0x04
#define NE2K_DCR_LS   0x08
#define NE2K_DCR_ARM  0x10
#define NE2K_DCR_FT0  0x20
#define NE2K_DCR_FT1  0x40

#define NE2K_TX_START       0x40
#define NE2K_RX_START       0x46
#define NE2K_RX_STOP        0x80
#define NE2K_TX_BUFFER_SIZE 0x06

#define NE2K_MIN_FRAME   60
#define NE2K_MAX_FRAME   1518
#define NE2K_HEADER_SIZE 4

#endif