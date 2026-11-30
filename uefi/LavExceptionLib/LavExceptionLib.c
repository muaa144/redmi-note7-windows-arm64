/** @file
  LavExceptionLib - DefaultExceptionHandler that dumps CPU fault registers onto the screen
  as binary bars (no UART on lavender).

  Layout (MSB on the left, groups of 4 bits):
    y=700   red banner          -> "an exception happened in firmware context"
    y=760   ESR_EL1   (64 bits)
    y=860   ELR_EL1   (64 bits)  faulting instruction address
    y=960   FAR_EL1   (64 bits)  faulting data address
    y=1060  ExceptionType (8 bits)
  bit = 1 -> white, bit = 0 -> dark blue
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/PcdLib.h>
#include <Protocol/DebugSupport.h>
#include <Library/DefaultExceptionHandlerLib.h>

#define FB_W  1080

STATIC
VOID
Fill (
  UINT32  *Fb,
  UINTN   X0,
  UINTN   Y0,
  UINTN   W,
  UINTN   H,
  UINT32  C
  )
{
  UINTN  X, Y;
  for (Y = Y0; Y < Y0 + H; Y++) {
    for (X = X0; X < X0 + W && X < FB_W; X++) {
      Fb[Y * FB_W + X] = C;
    }
  }
}

STATIC
VOID
Bits (
  UINT32  *Fb,
  UINTN   Y,
  UINT64  V,
  UINTN   N
  )
{
  UINTN  I, X = 15;
  for (I = 0; I < N; I++) {
    UINTN  Bit = N - 1 - I;
    Fill (Fb, X, Y, 13, 70, ((V >> Bit) & 1) ? 0xFFFFFFFF : 0xFF202060);
    X += 15;
    if ((Bit % 4) == 0) {
      X += 6;
    }
  }
}

VOID
EFIAPI
DefaultExceptionHandler (
  IN     EFI_EXCEPTION_TYPE  ExceptionType,
  IN OUT EFI_SYSTEM_CONTEXT  SystemContext
  )
{
  UINT32  *Fb = (UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);

  Fill (Fb, 0, 690, FB_W, 50, 0xFFFF0000);                       // banner
  Bits (Fb, 760, SystemContext.SystemContextAArch64->ESR, 64);
  Bits (Fb, 860, SystemContext.SystemContextAArch64->ELR, 64);
  Bits (Fb, 960, SystemContext.SystemContextAArch64->FAR, 64);
  Bits (Fb, 1060, (UINT64)ExceptionType, 8);
  for ( ; ; ) {
  }
}
