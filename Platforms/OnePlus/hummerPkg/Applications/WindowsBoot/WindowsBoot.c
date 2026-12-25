#include <Uefi.h>
#include <PiPei.h>
#include <Guid/Fdt.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MsBootOptionsLib.h>
#include <Library/MsBootPolicyLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/WindowsKernelPatchLib.h>
#include <Protocol/EFIUsbMsd.h>
#include <Protocol/BlockIo.h>
#include <Protocol/UsbFunctionIo.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BootLogo2.h>
#include <Library/BmpSupportLib.h>
#include <Library/DxeServicesLib.h>
#include <LinuxPayload.h>
#include "Pcie0.h"

STATIC EFI_GUID mPayloadGuid = HUMMER_LINUX_PAYLOAD_HOB_GUID;
VOID HummerUpdateCpuSmbios (EFI_HANDLE ImageHandle);

STATIC VOID
ShowLogo (VOID)
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  EDKII_BOOT_LOGO2_PROTOCOL *Logo;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Black = {0};
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Pixels = NULL;
  VOID *Bmp;
  UINTN Size, Width, Height, X, Y;
  EFI_STATUS Status;

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      EFI_ERROR (GetSectionFromAnyFv (&gAlsLogoGuid, EFI_SECTION_RAW, 0, &Bmp, &Size))) {
    return;
  }
  Status = TranslateBmpToGopBlt (Bmp, Size, &Pixels, &Size, &Height, &Width);
  FreePool (Bmp);
  if (EFI_ERROR (Status)) {
    return;
  }
  X = Gop->Mode->Info->HorizontalResolution;
  Y = Gop->Mode->Info->VerticalResolution;
  if (Width <= X * 2 / 5 && Height <= Y * 2 / 5) {
    Gop->Blt (Gop, &Black, EfiBltVideoFill, 0, 0, 0, 0, X, Y, 0);
    X = (X - Width) / 2;
    Y = (Y * 382 + 500) / 1000 - Height / 2;
    if (!EFI_ERROR (Gop->Blt (Gop, Pixels, EfiBltBufferToVideo, 0, 0, X, Y, Width, Height, 0)) &&
        !EFI_ERROR (gBS->LocateProtocol (&gEdkiiBootLogo2ProtocolGuid, NULL, (VOID **)&Logo))) {
      Logo->SetBootLogo (Logo, Pixels, X, Y, Width, Height);
    }
  }
  FreePool (Pixels);
}

STATIC
EFI_STATUS
BootWindows (
  IN EFI_HANDLE ImageHandle,
  IN EFI_HANDLE FileSystemHandle,
  IN EFI_HANDLE *FileSystems,
  IN UINTN FileSystemCount
  )
{
  EFI_STATUS Status;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_HANDLE Child;

  Path = FileDevicePath (FileSystemHandle, L"\\EFI\\BOOT\\BOOTAA64.EFI");
  if (Path == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = gBS->LoadImage (TRUE, ImageHandle, Path, NULL, 0, &Child);
  FreePool (Path);
  if (!EFI_ERROR (Status)) {
    Pcie0Initialize ();
    MmioWrite32 (0x0F135004, 0);
    MmioWrite32 (0x0F135000, 0x200);
    {
      CONST CHAR8 *Names[] = { "ldob1", "ldob9" };
      CONST UINT32 Voltages[] = { 1800, 3056 };
      CONST UINT32 Offsets[] = { 0, 8, 4 };
      for (UINTN Rail = 0; Rail < ARRAY_SIZE (Names); Rail++) {
        UINT32 Address = CmdDbAddress (Names[Rail]);
        UINT32 Values[] = { Voltages[Rail], 7, 1 };
        if (Address != 0) { RpmhWrite (Address, ARRAY_SIZE (Values), Offsets, Values); }
      }
    }
    FirmwareInitialize (FileSystems, FileSystemCount);
    Status = InstallWindowsKernelPatch ();
    if (!EFI_ERROR (Status)) {
      HummerUpdateCpuSmbios (ImageHandle);
      ShowLogo ();
      Status = gBS->StartImage (Child, NULL, NULL);
    }
    UninstallWindowsKernelPatch ();
    gBS->UnloadImage (Child);
  }
  return Status;
}

STATIC EFI_STATUS
ReservePlatformMemory (VOID)
{
  EFI_MEMORY_DESCRIPTOR *Map = NULL;
  EFI_MEMORY_DESCRIPTOR *Descriptor;
  EFI_PHYSICAL_ADDRESS Start;
  EFI_PHYSICAL_ADDRESS End;
  EFI_PHYSICAL_ADDRESS Limit;
  EFI_PHYSICAL_ADDRESS RamStart;
  EFI_PHYSICAL_ADDRESS RamEnd;
  EFI_HOB_GUID_TYPE *Hob;
  CONST HUMMER_LINUX_PAYLOAD_HOB *Payload;
  CONST VOID *Dtb;
  CONST UINT64 *Ranges;
  EFI_STATUS Status;
  UINTN MapSize = 0;
  UINTN BufferSize;
  UINTN DescriptorSize;
  UINTN MapKey;
  UINTN Offset;
  INT32 Node;
  INT32 Length;
  INT32 Index;
  UINT32 Version;

  Dtb = NULL;
  Hob = GetFirstGuidHob (&mPayloadGuid);
  if (Hob != NULL) {
    if (GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (*Payload)) {
      return EFI_COMPROMISED_DATA;
    }
    Payload = GET_GUID_HOB_DATA (Hob);
    if (Payload->DtbOffset > Payload->SourceSize ||
        Payload->DtbSize > Payload->SourceSize - Payload->DtbOffset) {
      return EFI_COMPROMISED_DATA;
    }
    Dtb = (CONST VOID *)(UINTN)(Payload->SourceStart + Payload->DtbOffset);
    if (FdtCheckHeader (Dtb) != 0 || FdtTotalSize (Dtb) > Payload->DtbSize) {
      return EFI_COMPROMISED_DATA;
    }
  } else {
    Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, (VOID **)&Dtb);
    if (EFI_ERROR (Status) || Dtb == NULL) {
      return EFI_SUCCESS;
    }
    if (FdtCheckHeader (Dtb) != 0) {
      return EFI_COMPROMISED_DATA;
    }
  }
  Node = FdtPathOffset (Dtb, "/memory@81960000");
  if (Node < 0) {
    return EFI_COMPROMISED_DATA;
  }
  Ranges = FdtGetProp (Dtb, Node, "reg", &Length);
  if (Ranges == NULL || Length <= 0 || Length % 16 != 0) {
    return EFI_COMPROMISED_DATA;
  }
  RamEnd = 0;
  for (Index = 0; Index < Length / 8; Index += 2) {
    RamStart = SwapBytes64 (ReadUnaligned64 (&Ranges[Index]));
    Limit = SwapBytes64 (ReadUnaligned64 (&Ranges[Index + 1]));
    if (RamStart < RamEnd || Limit == 0 || Limit > MAX_UINT64 - RamStart ||
        ((RamStart | Limit) & EFI_PAGE_MASK) != 0) {
      return EFI_COMPROMISED_DATA;
    }
    RamEnd = RamStart + Limit;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescriptorSize, &Version);
  while (Status == EFI_BUFFER_TOO_SMALL) {
    if (Map != NULL) {
      FreePool (Map);
    }
    BufferSize = MapSize + 2 * DescriptorSize;
    Map = AllocatePool (BufferSize);
    if (Map == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    MapSize = BufferSize;
    Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescriptorSize, &Version);
  }
  if (!EFI_ERROR (Status)) {
    for (Offset = 0; Offset < MapSize; Offset += DescriptorSize) {
      Descriptor = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);
      if (Descriptor->Type != EfiConventionalMemory) {
        continue;
      }
      Start = Descriptor->PhysicalStart;
      End = Start + EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages);
      for (Index = 0; Start < End; Index += 2) {
        Limit = End;
        RamEnd = End;
        if (Index < Length / 8) {
          RamStart = SwapBytes64 (ReadUnaligned64 (&Ranges[Index]));
          RamEnd = RamStart + SwapBytes64 (ReadUnaligned64 (&Ranges[Index + 1]));
          Limit = MIN (End, RamStart);
        }
        if (Start < Limit) {
          Status = gBS->AllocatePages (
            AllocateAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (Limit - Start), &Start);
          if (EFI_ERROR (Status)) {
            goto done;
          }
        }
        Start = MAX (Start, MIN (End, RamEnd));
      }
    }
  }
done:
  if (Map != NULL) {
    FreePool (Map);
  }
  return Status;
}

STATIC BOOLEAN
ConsumeEfrRequest (EFI_HANDLE Handle)
{
  EFI_PARTITION_INFO_PROTOCOL *Partition;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root, *Marker;
  EFI_STATUS Status;

  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiPartitionInfoProtocolGuid, (VOID **)&Partition)) ||
      !Partition->System ||
      EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
      EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
    return FALSE;
  }
  Status = Root->Open (Root, &Marker, L"EFR.once", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }
  Marker->Delete (Marker);
  return TRUE;
}

EFI_STATUS
EFIAPI
WindowsBootEntry (
  IN EFI_HANDLE ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  EFI_STATUS Status;
  EFI_USB_MSD_PROTOCOL *Msd;
  EFI_USBFN_IO_PROTOCOL *Usb;
  EFI_HANDLE *Handles;
  UINTN Count;
  UINTN Index;
  EFI_DEVICE_PATH_PROTOCOL *DevicePath;

  Status = ReservePlatformMemory ();
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->LocateProtocol (&gEfiUsbMsdProtocolGuid, NULL, (VOID **)&Msd);
  if (!EFI_ERROR (Status) && Msd->StopDevice != NULL) {
    Status = Msd->StopDevice (Msd);
    if (EFI_ERROR (Status) && Status != EFI_NOT_READY) {
      return Status;
    }
  }

  Status = EfiEventGroupSignal (&gUsbControllerInitGuid);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->LocateHandleBuffer (
    ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      DevicePath = DevicePathFromHandle (Handles[Index]);
      if (DevicePath != NULL && !MsBootPolicyLibIsDevicePathUsb (DevicePath)) {
        gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
      }
    }
    FreePool (Handles);
  }

  Status = gBS->LocateProtocol (&gEfiUsbfnIoProtocolGuid, NULL, (VOID **)&Usb);
  if (!EFI_ERROR (Status) && Usb != NULL) {
    Status = Usb->StartController (Usb);
    if (Status == EFI_ALREADY_STARTED) {
      Status = EFI_SUCCESS;
    }
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Status = gBS->LocateHandleBuffer (
    ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = EFI_NOT_FOUND;
  for (Index = 0; Index < Count; Index++) {
    DevicePath = DevicePathFromHandle (Handles[Index]);
    if (DevicePath == NULL || MsBootPolicyLibIsDevicePathUsb (DevicePath)) {
      continue;
    }
    if (ConsumeEfrRequest (Handles[Index])) {
      EFI_BOOT_MANAGER_LOAD_OPTION Option;
      Status = MsBootOptionsLibGetDefaultBootApp (&Option, NULL);
      if (!EFI_ERROR (Status)) {
        EfiBootManagerBoot (&Option);
        Status = Option.Status;
        EfiBootManagerFreeLoadOption (&Option);
      }
      break;
    }
    Status = BootWindows (ImageHandle, Handles[Index], Handles, Count);
    if (!EFI_ERROR (Status)) {
      break;
    }
  }

  FreePool (Handles);
  return Status;
}
