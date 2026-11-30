#pragma once

// 0 = ok; 100 bad length, 101 no channel for this peripheral, 0x200 timeout, 0x202/4/8 failure/denied/dropped
ULONG SpmiRead(_In_ ULONG Sid, _In_ ULONG Addr, _Out_writes_(Len) UCHAR *Buf, _In_ ULONG Len);
ULONG SpmiWrite(_In_ ULONG Sid, _In_ ULONG Addr, _In_ UCHAR Value);
VOID SpmiUnmap(VOID);
