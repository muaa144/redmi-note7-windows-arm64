/** @file
  LavMarkerDxe - boot progress "beacons" for Windows-on-lavender debugging.
  No UART on the phone, so we paint 160x160 squares straight into the framebuffer.

  Row 1 (y=60):
    x=60   GREEN   ExitBootServices notify (TPL_NOTIFY, registered early)
    x=260  BLUE    SetVirtualAddressMap entered (gRT hook)
    x=460  WHITE   SetVirtualAddressMap returned OK (RED-ish = error)
    x=660  CYAN    our SVAM notify ran
  Row 2 (y=260):
    x=60   MAGENTA ExitBootServices ENTERED (gBS hook)
    x=260  ORANGE  late EBS notify (TPL_CALLBACK, registered at ReadyToBoot = runs last)
    x=460  WHITE   ExitBootServices RETURNED OK (RED = returned error)
**/
#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Library/UefiLib.h>
#include <Library/PcdLib.h>

STATIC EFI_EVENT                    mExitBsEvent;
STATIC EFI_EVENT                    mLateExitBsEvent;
STATIC EFI_EVENT                    mReadyToBootEvent;
STATIC EFI_EVENT                    mVirtEvent;
STATIC UINT32                       *mFb;
STATIC UINTN                        mWidth;
STATIC EFI_SET_VIRTUAL_ADDRESS_MAP  mOrigSvam;
STATIC EFI_EXIT_BOOT_SERVICES       mOrigEbs;
STATIC BOOLEAN                      mAfterEbs;
STATIC BOOLEAN                      mVirtual;

#define C_GREEN    0xFF00FF00
#define C_BLUE     0xFFFF0000
#define C_WHITE    0xFFFFFFFF
#define C_RED      0xFF0000FF
#define C_CYAN     0xFFFFFF00
#define C_MAGENTA  0xFFFF00FF
#define C_ORANGE   0xFF0080FF

STATIC
VOID
PaintSquare (
  UINTN   X0,
  UINTN   Y0,
  UINT32  Color
  )
{
  UINTN  X, Y;
  for (Y = Y0; Y < Y0 + 160; Y++) {
    for (X = X0; X < X0 + 160; X++) {
      mFb[Y * mWidth + X] = Color;
    }
  }
}

STATIC
VOID
FixCrc (
  EFI_TABLE_HEADER  *Hdr
  )
{
  UINT32  Crc = 0;
  Hdr->CRC32 = 0;
  gBS->CalculateCrc32 ((UINT8 *)Hdr, Hdr->HeaderSize, &Crc);
  Hdr->CRC32 = Crc;
}

STATIC
EFI_STATUS
EFIAPI
HookedSetVirtualAddressMap (
  IN UINTN                  MemoryMapSize,
  IN UINTN                  DescriptorSize,
  IN UINT32                 DescriptorVersion,
  IN EFI_MEMORY_DESCRIPTOR  *VirtualMap
  )
{
  EFI_STATUS  Status;
  UINT32      *Fb = mFb;

  PaintSquare (260, 60, C_BLUE);
  mVirtual = TRUE;   // runtime hooks stop painting from here on (FB will not be mapped virtually)
  Status = mOrigSvam (MemoryMapSize, DescriptorSize, DescriptorVersion, VirtualMap);
  mFb = Fb;
  PaintSquare (460, 60, EFI_ERROR (Status) ? C_RED : C_WHITE);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookedExitBootServices (
  IN EFI_HANDLE  ImageHandle,
  IN UINTN       MapKey
  )
{
  EFI_STATUS  Status;

  PaintSquare (60, 260, C_MAGENTA);
  Status = mOrigEbs (ImageHandle, MapKey);
  PaintSquare (460, 260, EFI_ERROR (Status) ? C_RED : C_WHITE);
  if (!EFI_ERROR (Status)) {
    mAfterEbs = TRUE;
  }
  return Status;
}

// ---- Row 3 (y=460): runtime service calls AFTER ExitBootServices (physical mode only)
//   x=60 GetTime  x=260 GetVariable  x=460 SetVariable  x=660 GetNextVariableName
//   big square = entered, small white square inside = returned
STATIC EFI_GET_TIME              mOrigGetTime;
STATIC EFI_GET_VARIABLE           mOrigGetVariable;
STATIC EFI_SET_VARIABLE           mOrigSetVariable;
STATIC EFI_GET_NEXT_VARIABLE_NAME mOrigGetNextVariableName;

STATIC VOID RtEnter (UINTN X) { if (mAfterEbs && !mVirtual) { PaintSquare (X, 460, 0xFFFFFF00); } }
STATIC
VOID
RtLeave (
  UINTN  X
  )
{
  UINTN  Px, Py;
  if (mAfterEbs && !mVirtual) {
    for (Py = 500; Py < 580; Py++) {
      for (Px = X + 40; Px < X + 120; Px++) {
        mFb[Py * mWidth + Px] = C_WHITE;
      }
    }
  }
}

STATIC EFI_STATUS EFIAPI HGetTime (OUT EFI_TIME *T, OUT EFI_TIME_CAPABILITIES *C)
{ EFI_STATUS S; RtEnter (60); S = mOrigGetTime (T, C); RtLeave (60); return S; }
STATIC EFI_STATUS EFIAPI HGetVariable (IN CHAR16 *N, IN EFI_GUID *G, OUT UINT32 *A, IN OUT UINTN *Sz, OUT VOID *D)
{ EFI_STATUS S; RtEnter (260); S = mOrigGetVariable (N, G, A, Sz, D); RtLeave (260); return S; }
STATIC EFI_STATUS EFIAPI HSetVariable (IN CHAR16 *N, IN EFI_GUID *G, IN UINT32 A, IN UINTN Sz, IN VOID *D)
{ EFI_STATUS S; RtEnter (460); S = mOrigSetVariable (N, G, A, Sz, D); RtLeave (460); return S; }
STATIC EFI_STATUS EFIAPI HGetNextVariableName (IN OUT UINTN *Sz, IN OUT CHAR16 *N, IN OUT EFI_GUID *G)
{ EFI_STATUS S; RtEnter (660); S = mOrigGetNextVariableName (Sz, N, G); RtLeave (660); return S; }

STATIC
VOID
HookRuntime (
  VOID
  )
{
  if (gRT->GetTime != HGetTime)                         { mOrigGetTime = gRT->GetTime; gRT->GetTime = HGetTime; }
  if (gRT->GetVariable != HGetVariable)                 { mOrigGetVariable = gRT->GetVariable; gRT->GetVariable = HGetVariable; }
  if (gRT->SetVariable != HSetVariable)                 { mOrigSetVariable = gRT->SetVariable; gRT->SetVariable = HSetVariable; }
  if (gRT->GetNextVariableName != HGetNextVariableName) { mOrigGetNextVariableName = gRT->GetNextVariableName; gRT->GetNextVariableName = HGetNextVariableName; }
  FixCrc (&gRT->Hdr);
}

STATIC VOID EFIAPI OnExitBootServices (IN EFI_EVENT E, IN VOID *C)     { PaintSquare (60, 60, C_GREEN); }
STATIC VOID EFIAPI OnLateExitBootServices (IN EFI_EVENT E, IN VOID *C) { PaintSquare (260, 260, C_ORANGE); }
STATIC VOID EFIAPI OnVirtualAddressChange (IN EFI_EVENT E, IN VOID *C) { PaintSquare (660, 60, C_CYAN); }

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  // registered as late as possible -> runs after every other TPL_CALLBACK EBS notify
  if (mLateExitBsEvent == NULL) {
    gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_CALLBACK, OnLateExitBootServices, NULL, &mLateExitBsEvent);
  }
  HookRuntime ();
  // (re)install the EBS hook in case someone replaced gBS->ExitBootServices meanwhile
  if (gBS->ExitBootServices != HookedExitBootServices) {
    mOrigEbs              = gBS->ExitBootServices;
    gBS->ExitBootServices = HookedExitBootServices;
    FixCrc (&gBS->Hdr);
  }
}

EFI_STATUS
EFIAPI
LavMarkerDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  mFb    = (UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  mWidth = FixedPcdGet32 (PcdMipiFrameBufferWidth);

  mOrigSvam                 = gRT->SetVirtualAddressMap;
  gRT->SetVirtualAddressMap = HookedSetVirtualAddressMap;
  FixCrc (&gRT->Hdr);

  mOrigEbs              = gBS->ExitBootServices;
  gBS->ExitBootServices = HookedExitBootServices;
  FixCrc (&gBS->Hdr);

  gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, OnExitBootServices, NULL, &mExitBsEvent);
  gBS->CreateEvent (EVT_SIGNAL_VIRTUAL_ADDRESS_CHANGE, TPL_NOTIFY, OnVirtualAddressChange, NULL, &mVirtEvent);
  EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &mReadyToBootEvent);
  return EFI_SUCCESS;
}
