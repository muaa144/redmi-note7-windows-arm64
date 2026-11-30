/*++

Polled I2C master for the SDM660 BLSP1 QUP1 (qcom,i2c-qup-v2.2.1) - FIFO mode with V2 tags.
Register protocol re-implemented from mainline Linux drivers/i2c/busses/i2c-qup.c;
clock/pin numbers from drivers/clk/qcom/gcc-sdm660.c, drivers/pinctrl/qcom/pinctrl-sdm660.c
and the lavender device tree. Proven on hardware by the LavSDHC v0.22 touch probe.

  GCC   gcc_blsp1_ahb_clk: vote 0x52004 bit17 / halt 0x17004
        blsp1_qup1_i2c_apps_clk_src: RCG 0x19020 (XO 19.2 MHz) / branch CBCR 0x19008
  TLMM  south tile 0x03100000: GPIO2 SDA, GPIO3 SCL -> function 3 (blsp_i2c1)
  QUP   0x0C175000
--*/

#include <ntddk.h>
#include "qupi2c.h"

#define GCC_BASE        0x00100000ULL
#define QUP1_BASE       0x0C175000ULL
#define TLMM_SOUTH      0x03100000ULL

#define QUP_CONFIG          0x000
#define QUP_STATE           0x004
#define QUP_IO_MODE         0x008
#define QUP_SW_RESET        0x00C
#define QUP_OPERATIONAL     0x018
#define QUP_ERROR_FLAGS     0x01C
#define QUP_MX_OUTPUT_CNT   0x100
#define QUP_OUT_FIFO_BASE   0x110
#define QUP_MX_WRITE_CNT    0x150
#define QUP_MX_INPUT_CNT    0x200
#define QUP_MX_READ_CNT     0x208
#define QUP_IN_FIFO_BASE    0x218
#define QUP_I2C_CLK_CTL     0x400
#define QUP_I2C_STATUS      0x404
#define QUP_I2C_MASTER_GEN  0x408

#define ST_RESET    0
#define ST_RUN      1
#define ST_PAUSE    3
#define ST_VALID    (1u << 2)
#define ST_MASTGEN  (1u << 4)

#define OP_OUT_NOT_EMPTY  (1u << 4)
#define OP_IN_NOT_EMPTY   (1u << 5)
#define OP_OUT_SVC        (1u << 8)
#define OP_IN_SVC         (1u << 9)

#define CFG_I2C           ((2u << 8) | 7u)
#define CFG_NO_INPUT      (1u << 7)
#define MX_DURING_RUN     (1u << 31)
#define IO_REPACK         ((1u << 14) | (1u << 15))
#define I2C_STATUS_ERR    0x38000FCu
#define I2C_BUS_ACTIVE    (1u << 8)
#define QUP_ERR_MASK      0x7Cu

#define TAG_START         0x81
#define TAG_DATAWR        0x82
#define TAG_DATAWR_STOP   0x83
#define TAG_DATARD_STOP   0x87

// 400 kHz from 19.2 MHz (33/66 duty): fs_div = (48 - 6) * 2 / 3 = 28
#define QUP_CLK_CTL_400K  ((14u << 16) | (3u << 8) | 28u)

static volatile ULONG *gGcc52, *gGcc17, *gGcc19, *gQup, *gGpio2, *gGpio3;

#define R32(base, off)      ((base)[(off) / 4])
#define W32(base, off, v)   ((base)[(off) / 4] = (v))

static PVOID
MapPage(_In_ ULONGLONG Pa)
{
    PHYSICAL_ADDRESS P;
    P.QuadPart = Pa;
    return MmMapIoSpaceEx(P, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
}

ULONG
QupInit(VOID)
{
    if (gQup == NULL) {
        gGcc52 = (volatile ULONG *) MapPage(GCC_BASE + 0x52000);
        gGcc17 = (volatile ULONG *) MapPage(GCC_BASE + 0x17000);
        gGcc19 = (volatile ULONG *) MapPage(GCC_BASE + 0x19000);
        gGpio2 = (volatile ULONG *) MapPage(TLMM_SOUTH + 0x2000);
        gGpio3 = (volatile ULONG *) MapPage(TLMM_SOUTH + 0x3000);
        gQup   = (volatile ULONG *) MapPage(QUP1_BASE);
        if (!gGcc52 || !gGcc17 || !gGcc19 || !gGpio2 || !gGpio3 || !gQup) {
            gQup = NULL;
            return 1;
        }
    }
    W32(gGcc52, 0x004, R32(gGcc52, 0x004) | (1u << 17));          // vote BLSP1 AHB on
    W32(gGcc19, 0x024, (R32(gGcc19, 0x024) & ~0x71Fu) | 1u);       // RCG: XO, div 1
    W32(gGcc19, 0x020, R32(gGcc19, 0x020) | 1u);                   // RCG update
    KeStallExecutionProcessor(100);
    W32(gGcc19, 0x008, R32(gGcc19, 0x008) | 1u);                   // CBCR enable
    KeStallExecutionProcessor(500);
    W32(gGpio2, 0, (3u << 2));                                      // blsp_i2c1, 2 mA, no pull
    W32(gGpio3, 0, (3u << 2));
    KeStallExecutionProcessor(50);
    return (R32(gGcc19, 0x008) & 0x80000000u) ? 2 : 0;             // CLK_OFF still set?
}

static BOOLEAN
QupPollState(_In_ ULONG Want, _In_ ULONG Mask)
{
    ULONG I;
    for (I = 0; I < 20000; I++) {
        ULONG S = R32(gQup, QUP_STATE);
        if ((S & ST_VALID) && ((S & Mask) == Want)) {
            return TRUE;
        }
        KeStallExecutionProcessor(5);
    }
    return FALSE;
}

static BOOLEAN
QupSetState(_In_ ULONG State)
{
    if (!QupPollState(0, 0)) {
        return FALSE;
    }
    W32(gQup, QUP_STATE, State);
    return QupPollState(State, 3);
}

static BOOLEAN
QupErrors(VOID)
{
    ULONG Bus = R32(gQup, QUP_I2C_STATUS) & I2C_STATUS_ERR;
    ULONG Qe  = R32(gQup, QUP_ERROR_FLAGS) & QUP_ERR_MASK;
    if (Bus || Qe) {
        if (Qe)  W32(gQup, QUP_ERROR_FLAGS, Qe);
        if (Bus) W32(gQup, QUP_I2C_STATUS, Bus);
        return TRUE;
    }
    return FALSE;
}

static VOID
QupPushBytes(_In_reads_(Len) const UCHAR *B, _In_ ULONG Len)
{
    ULONG I, Word = 0, Pos = 0;
    for (I = 0; I < Len; I++) {
        Word |= ((ULONG) B[I]) << (Pos * 8);
        if (++Pos == 4) {
            W32(gQup, QUP_OUT_FIFO_BASE, Word);
            Word = 0;
            Pos = 0;
        }
    }
    if (Pos) {
        W32(gQup, QUP_OUT_FIFO_BASE, Word);
    }
}

ULONG
QupXfer(_In_ UCHAR Addr, _In_reads_(Wlen) const UCHAR *W, _In_ ULONG Wlen,
        _Out_writes_opt_(Rlen) UCHAR *R, _In_ ULONG Rlen)
{
    UCHAR Buf[80];
    ULONG I, Got, Tries;

    if (gQup == NULL) return 100;
    W32(gQup, QUP_SW_RESET, 1);
    if (!QupPollState(ST_RESET, 3)) return 1;
    W32(gQup, QUP_CONFIG, CFG_I2C);
    W32(gQup, QUP_I2C_MASTER_GEN, 1);
    if (!QupPollState(ST_MASTGEN, ST_MASTGEN)) return 2;
    W32(gQup, QUP_IO_MODE, IO_REPACK);
    W32(gQup, QUP_MX_OUTPUT_CNT, 0);
    W32(gQup, QUP_MX_INPUT_CNT, 0);

    {
        BOOLEAN Last = (Rlen == 0);
        ULONG N = 0;
        Buf[N++] = TAG_START;
        Buf[N++] = (UCHAR)(Addr << 1);
        Buf[N++] = Last ? TAG_DATAWR_STOP : TAG_DATAWR;
        Buf[N++] = (UCHAR) Wlen;
        for (I = 0; I < Wlen && N < sizeof(Buf); I++) Buf[N++] = W[I];
        W32(gQup, QUP_MX_WRITE_CNT, N);
        W32(gQup, QUP_CONFIG, CFG_I2C | CFG_NO_INPUT);
        if (!QupSetState(ST_RUN)) return 3;
        W32(gQup, QUP_I2C_CLK_CTL, QUP_CLK_CTL_400K);
        if (!QupSetState(ST_PAUSE)) return 4;
        QupPushBytes(Buf, N);
        if (!QupSetState(ST_RUN)) return 5;
        for (Tries = 0; Tries < 20000; Tries++) {        // ~100 ms
            ULONG Op = R32(gQup, QUP_OPERATIONAL);
            if (QupErrors()) return 6;
            if (!(Op & OP_OUT_NOT_EMPTY) && (Op & OP_OUT_SVC)) {
                W32(gQup, QUP_OPERATIONAL, OP_OUT_SVC);
                break;
            }
            KeStallExecutionProcessor(5);
        }
        if (Tries >= 20000) return 7;
        if (!Last) {
            KeStallExecutionProcessor(50);
            if (QupErrors()) return 8;
            if (!QupSetState(ST_PAUSE)) return 9;
        }
    }

    if (Rlen) {
        ULONG Total = 2 + Rlen, Pos = 0;
        Buf[0] = TAG_START;
        Buf[1] = (UCHAR)((Addr << 1) | 1);
        Buf[2] = TAG_DATARD_STOP;
        Buf[3] = (UCHAR) Rlen;
        W32(gQup, QUP_MX_WRITE_CNT, MX_DURING_RUN | 4);
        W32(gQup, QUP_MX_READ_CNT, MX_DURING_RUN | Total);
        W32(gQup, QUP_CONFIG, CFG_I2C);
        QupPushBytes(Buf, 4);
        if (!QupSetState(ST_RUN)) return 10;
        Got = 0;
        for (Tries = 0; Tries < 40000 && Got < Total; Tries++) {
            ULONG Op = R32(gQup, QUP_OPERATIONAL);
            if (QupErrors()) return 11;
            if (Op & OP_IN_NOT_EMPTY) {
                ULONG Wd = R32(gQup, QUP_IN_FIFO_BASE);
                for (I = 0; I < 4 && Got < Total; I++, Got++) {
                    if (Got >= 2) {
                        R[Pos++] = (UCHAR)(Wd >> (I * 8));
                    }
                }
                if (Op & OP_IN_SVC) W32(gQup, QUP_OPERATIONAL, OP_IN_SVC);
                continue;
            }
            KeStallExecutionProcessor(2);
        }
        if (Got < Total) return 12;
    }

    for (Tries = 0; Tries < 20000; Tries++) {
        if (!(R32(gQup, QUP_I2C_STATUS) & I2C_BUS_ACTIVE)) break;
        KeStallExecutionProcessor(2);
    }
    QupSetState(ST_RESET);
    return 0;
}

//
// NT36672A: point the FW xdata window at EVENT_BUF_ADDR (0x21C00) and check the FW info
// (fw_ver + ~fw_ver == 0xFF).
//
ULONG
NvtInit(VOID)
{
    UCHAR B[20];
    ULONG Rc;
    B[0] = 0xFF; B[1] = 0x02; B[2] = 0x1C;
    Rc = QupXfer(0x01, B, 3, NULL, 0);
    if (Rc) return 0x100 | Rc;
    RtlZeroMemory(B, sizeof(B));
    B[0] = 0x78;
    Rc = QupXfer(0x01, B, 1, B + 1, 16);
    if (Rc) return 0x200 | Rc;
    return 0;                       // FW info is informational only (B[1] = fw_ver)
}
