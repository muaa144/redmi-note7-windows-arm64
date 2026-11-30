#pragma once
// Polled BLSP1 QUP1 I2C master + NT36672A helpers (see qupi2c.c)
ULONG QupInit(VOID);
ULONG QupXfer(_In_ UCHAR Addr, _In_reads_(Wlen) const UCHAR *W, _In_ ULONG Wlen,
              _Out_writes_opt_(Rlen) UCHAR *R, _In_ ULONG Rlen);
ULONG NvtInit(VOID);
