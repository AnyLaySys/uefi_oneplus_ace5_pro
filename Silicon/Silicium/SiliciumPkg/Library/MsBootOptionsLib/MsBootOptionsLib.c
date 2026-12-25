/**
  Copyright (C) Microsoft Corporation. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/BaseLib.h>
#include <Library/DevicePathLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/PlatformBootOptionsLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiLib.h>
#include <Protocol/LoadedImage.h>
#include <BootOptions.h>

STATIC EFI_GUID mLinuxBootGuid = HUMMER_LINUX_BOOT_FILE_GUID;
STATIC EFI_GUID mGeneralBootGuid = HUMMER_GENERAL_BOOT_FILE_GUID;

STATIC EFI_STATUS
CreateFvBootOption (
  IN EFI_GUID *FileGuid,
  IN CHAR16 *Description,
  OUT EFI_BOOT_MANAGER_LOAD_OPTION *BootOption,
  IN UINT32 Attributes,
  IN UINT8 *OptionalData,
  IN UINT32 OptionalDataSize)
{
  EFI_LOADED_IMAGE_PROTOCOL *LoadedImage;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH FileNode;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_STATUS Status;

  Status = gBS->HandleProtocol (gImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&LoadedImage);
  if (EFI_ERROR (Status)) { return Status; }
  EfiInitializeFwVolDevicepathNode (&FileNode, FileGuid);
  Path = AppendDevicePathNode (DevicePathFromHandle (LoadedImage->DeviceHandle), (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
  if (Path == NULL) { return EFI_OUT_OF_RESOURCES; }
  Status = EfiBootManagerInitializeLoadOption (
    BootOption, LoadOptionNumberUnassigned, LoadOptionTypeBoot, Attributes,
    Description, Path, OptionalData, OptionalDataSize);
  FreePool (Path);
  return Status;
}

EFI_STATUS EFIAPI
MsBootOptionsLibGetDefaultBootApp (
  IN OUT EFI_BOOT_MANAGER_LOAD_OPTION *LoadOption,
  IN CHAR8 *Parameter)
{
  return CreateFvBootOption (
    &mLinuxBootGuid, L"EFR", LoadOption,
    LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP,
    (UINT8 *)Parameter, Parameter == NULL ? 0 : (UINT32)AsciiStrSize (Parameter));
}

EFI_STATUS EFIAPI
MsBootOptionsLibGetBootManagerMenu (
  IN OUT EFI_BOOT_MANAGER_LOAD_OPTION *LoadOption,
  IN CHAR8 *Parameter)
{
  return CreateFvBootOption (
    PcdGetPtr (PcdBootManagerMenuFile), L"Boot Menu", LoadOption,
    LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP,
    (UINT8 *)Parameter, Parameter == NULL ? 0 : (UINT32)AsciiStrSize (Parameter));
}

STATIC VOID
RegisterFvBootOption (
  IN EFI_GUID *FileGuid,
  IN CHAR16 *Description,
  IN UINT32 Attributes,
  IN UINT8 *OptionalData,
  IN UINT32 OptionalDataSize)
{
  EFI_BOOT_MANAGER_LOAD_OPTION *Options;
  EFI_BOOT_MANAGER_LOAD_OPTION Option;
  UINTN Count;
  UINTN Index;

  if (EFI_ERROR (CreateFvBootOption (FileGuid, Description, &Option, Attributes, OptionalData, OptionalDataSize))) { return; }
  Options = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
  Index = EfiBootManagerFindLoadOption (&Option, Options, Count);
  if (Index == (UINTN)-1) {
    Option.Attributes ^= LOAD_OPTION_ACTIVE;
    Index = EfiBootManagerFindLoadOption (&Option, Options, Count);
    Option.Attributes ^= LOAD_OPTION_ACTIVE;
  }
  if (Index == (UINTN)-1) {
    EfiBootManagerAddLoadOptionVariable (&Option, (UINTN)-1);
  }
  EfiBootManagerFreeLoadOption (&Option);
  EfiBootManagerFreeLoadOptions (Options, Count);
}

VOID EFIAPI
MsBootOptionsLibRegisterDefaultBootOptions (VOID)
{
  EFI_PLATFORM_BOOT_OPTION *Options;
  UINT8 Count;

  GetPlatformBootOptions (&Options, &Count);
  if (Options != NULL) {
    for (UINTN Index = 0; Index < Count; Index++) {
      RegisterFvBootOption (Options[Index].AppGuid, Options[Index].AppName, Options[Index].LoadAttribute, NULL, 0);
    }
    FreePool (Options);
  }
  RegisterFvBootOption (&mGeneralBootGuid, L"General", LOAD_OPTION_ACTIVE | LOAD_OPTION_HIDDEN, NULL, 0);
  RegisterFvBootOption (&gMsBootPolicyFileGuid, L"USB", LOAD_OPTION_ACTIVE, (UINT8 *)"USB", sizeof ("USB"));
  RegisterFvBootOption (FixedPcdGetPtr (PcdUfpLoaderFile), L"FFU", LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP, NULL, 0);
}

EFI_BOOT_MANAGER_LOAD_OPTION * EFIAPI
MsBootOptionsLibGetDefaultOptions (OUT UINTN *OptionCount)
{
  *OptionCount = 0;
  return NULL;
}
