/*
 * lavgpugate.c - per-boot GPU gate (see lavgpugate.h). PASSIVE_LEVEL only (DriverEntry / StartDevice).
 * Draft for integration into lavsdhc (power helper owner) and lavpil (PIL owner). No state of its own.
 */
#include "lavgpugate.h"

#define LAVGPU_KEY_GATE  L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\lavsdhc\\Parameters"
#define LAVGPU_KEY_CTRL  L"\\Registry\\Machine\\System\\CurrentControlSet\\Control"
#define LAVGPU_KEY_SVC   L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\"
#define LAVGPU_TAG       'GvaL'

static NTSTATUS
LavGateOpen(_In_ PCWSTR Path, _In_ ACCESS_MASK Access, _Out_ PHANDLE Key)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Oa;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return ZwOpenKey(Key, Access, &Oa);
}

static NTSTATUS
LavGateQueryDword(_In_ HANDLE Key, _In_ PCWSTR Value, _Out_ PULONG Data)
{
    UCHAR Buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION) Buf;
    UNICODE_STRING Name;
    ULONG Len = 0;
    NTSTATUS St;

    RtlInitUnicodeString(&Name, Value);
    St = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, Info, sizeof(Buf), &Len);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    if (Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG)) {
        return STATUS_OBJECT_TYPE_MISMATCH;
    }
    *Data = *(UNALIGNED ULONG *) Info->Data;
    return STATUS_SUCCESS;
}

static NTSTATUS
LavGateSetDword(_In_ HANDLE Key, _In_ PCWSTR Value, _In_ ULONG Data)
{
    UNICODE_STRING Name;
    RtlInitUnicodeString(&Name, Value);
    return ZwSetValueKey(Key, &Name, 0, REG_DWORD, &Data, sizeof(Data));
}

static WCHAR
LavUp(_In_ WCHAR C)
{
    return (C >= L'a' && C <= L'z') ? (WCHAR) (C - L'a' + L'A') : C;
}

/* TRUE if the REG_SZ data contains Token as a whole word (case-insensitive). */
static BOOLEAN
LavHasToken(_In_reads_(Chars) PCWCH Text, _In_ ULONG Chars, _In_ PCWSTR Token)
{
    ULONG TokLen = 0, i, j;
    while (Token[TokLen] != L'\0') {
        TokLen++;
    }
    if (TokLen == 0 || Chars < TokLen) {
        return FALSE;
    }
    for (i = 0; i + TokLen <= Chars; i++) {
        if (i > 0 && Text[i - 1] != L' ' && Text[i - 1] != L'\t' && Text[i - 1] != L'/') {
            continue;
        }
        for (j = 0; j < TokLen && LavUp(Text[i + j]) == LavUp(Token[j]); j++) {
        }
        if (j == TokLen) {
            WCHAR After = (i + TokLen < Chars) ? Text[i + TokLen] : L'\0';
            if (After == L'\0' || After == L' ' || After == L'\t') {
                return TRUE;
            }
        }
    }
    return FALSE;
}

/* SystemStartOptions = the BCD/winload load options of this boot, e.g.
 * " BUSPARAMS=1  DEBUGPORT=NET ... TESTSIGNING  BOOTLOG  DEBUG  DISABLEDYNAMICTICK  NOVGA" (phone, 2026-11-14). */
static BOOLEAN
LavGateBootOption(_Inout_ PULONG Diag)
{
    HANDLE Key;
    UNICODE_STRING Name;
    PKEY_VALUE_PARTIAL_INFORMATION Info;
    ULONG Len = 0, Size = 2048;
    BOOLEAN Found = FALSE;
    NTSTATUS St;

    if (!NT_SUCCESS(LavGateOpen(LAVGPU_KEY_CTRL, KEY_QUERY_VALUE, &Key))) {
        *Diag |= LAVGPU_DIAG_OPTS_FAIL;
        return FALSE;
    }
    Info = (PKEY_VALUE_PARTIAL_INFORMATION) ExAllocatePoolWithTag(PagedPool, Size, LAVGPU_TAG);
    if (Info == NULL) {
        ZwClose(Key);
        *Diag |= LAVGPU_DIAG_OPTS_FAIL;
        return FALSE;
    }
    RtlInitUnicodeString(&Name, L"SystemStartOptions");
    St = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, Info, Size, &Len);
    if (NT_SUCCESS(St) && (Info->Type == REG_SZ || Info->Type == REG_EXPAND_SZ)) {
        Found = LavHasToken((PCWCH) Info->Data, Info->DataLength / sizeof(WCHAR), L"LAVGPU=1");
    } else {
        *Diag |= LAVGPU_DIAG_OPTS_FAIL;
    }
    ExFreePoolWithTag(Info, LAVGPU_TAG);
    ZwClose(Key);
    return Found;
}

BOOLEAN
LavGpuGateDecide(_Out_opt_ PULONG Diag)
{
    HANDLE Key;
    ULONG Mode = LAVGPU_GATE_OFF, D = 0;
    BOOLEAN Opt, On;

    PAGED_CODE();
    if (NT_SUCCESS(LavGateOpen(LAVGPU_KEY_GATE, KEY_QUERY_VALUE, &Key))) {
        if (!NT_SUCCESS(LavGateQueryDword(Key, L"GpuGate", &Mode))) {
            Mode = LAVGPU_GATE_OFF;
        }
        ZwClose(Key);
    }
    Opt = LavGateBootOption(&D);
    On = (Mode == LAVGPU_GATE_ON) || (Mode == LAVGPU_GATE_BOOTOPT && Opt);
    D |= (Opt ? LAVGPU_DIAG_OPTION : 0) | (On ? LAVGPU_DIAG_ENABLED : 0) |
         ((Mode > 3 ? 3 : Mode) << LAVGPU_DIAG_MODE_SHIFT);
    if (Diag != NULL) {
        *Diag = D;
    }
    return On;
}

/* Writes Start = 3 (demand) or 4 (disabled) for the services that exist; never creates a key. The value
 * is changed in the in-memory SYSTEM hive before PnP loads these drivers (they are demand start, the gate
 * runs in a boot driver). It reaches the disk only if this boot gets as far as SMSS - and every later boot
 * rewrites it anyway, so the on-disk value never matters. */
NTSTATUS
LavGpuGateApplyServices(_In_ BOOLEAN Enable, _Inout_opt_ PULONG Diag)
{
    static const PCWSTR Svc[] = { L"QCDX", L"qcsmmu" };
    static const ULONG Bit[] = { LAVGPU_DIAG_QCDX, LAVGPU_DIAG_QCSMMU };
    WCHAR Buf[128];
    UNICODE_STRING Path;
    HANDLE Key;
    ULONG i, D = 0;
    NTSTATUS St, Ret = STATUS_SUCCESS;

    PAGED_CODE();
    for (i = 0; i < RTL_NUMBER_OF(Svc); i++) {
        RtlInitEmptyUnicodeString(&Path, Buf, sizeof(Buf) - sizeof(WCHAR));
        St = RtlAppendUnicodeToString(&Path, LAVGPU_KEY_SVC);
        if (NT_SUCCESS(St)) {
            St = RtlAppendUnicodeToString(&Path, Svc[i]);
        }
        if (!NT_SUCCESS(St)) {
            continue;
        }
        Buf[Path.Length / sizeof(WCHAR)] = L'\0';
        if (!NT_SUCCESS(LavGateOpen(Buf, KEY_SET_VALUE, &Key))) {
            continue;                                   /* not installed yet: nothing to do */
        }
        St = LavGateSetDword(Key, L"Start", Enable ? SERVICE_DEMAND_START : SERVICE_DISABLED);
        ZwClose(Key);
        if (NT_SUCCESS(St)) {
            D |= Bit[i];
        } else {
            D |= LAVGPU_DIAG_SET_FAIL;
            Ret = St;
        }
    }
    if (Diag != NULL) {
        *Diag |= D;
    }
    return Ret;
}

VOID
LavGpuGateSaveDiag(_In_ ULONG Diag)
{
    HANDLE Key;
    PAGED_CODE();
    if (NT_SUCCESS(LavGateOpen(LAVGPU_KEY_GATE, KEY_SET_VALUE, &Key))) {
        LavGateSetDword(Key, L"GpuGateLast", Diag);
        ZwClose(Key);
    }
}
