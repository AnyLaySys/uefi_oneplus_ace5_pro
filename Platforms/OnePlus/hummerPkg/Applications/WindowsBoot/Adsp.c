#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MsBootPolicyLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/AcpiSystemDescriptionTable.h>
#include <Protocol/EFIScm.h>
#include <Protocol/scm_sip_interface.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>
#include "Pcie0.h"
#include "Registry.h"

#define ADSP_PAS_ID            1
#define ADSP_MEM_BASE          0x9EE00000
#define ADSP_MEM_SIZE          0x05080000
#define ADSP_DTB_PAS_ID        0x24
#define ADSP_DTB_MEM_BASE      0x9ED80000
#define ADSP_DTB_MEM_SIZE      0x00080000

#define MDT_TYPE_MASK          (7U << 24)
#define MDT_TYPE_HASH          (2U << 24)
#define MDT_RELOCATABLE        BIT27
#define ELF_PT_LOAD            1

typedef struct {
  UINT8   Ident[16];
  UINT16  Type;
  UINT16  Machine;
  UINT32  Version;
  UINT32  Entry;
  UINT32  PhOff;
  UINT32  ShOff;
  UINT32  Flags;
  UINT16  EhSize;
  UINT16  PhEntSize;
  UINT16  PhNum;
  UINT16  ShEntSize;
  UINT16  ShNum;
  UINT16  ShStrNdx;
} ADSP_ELF32_EHDR;

typedef struct {
  UINT32  Type;
  UINT32  Offset;
  UINT32  VAddr;
  UINT32  PAddr;
  UINT32  FileSz;
  UINT32  MemSz;
  UINT32  Flags;
  UINT32  Align;
} ADSP_ELF32_PHDR;

STATIC QCOM_SCM_PROTOCOL  *mScm;
STATIC BOOLEAN mCdspShared;
STATIC BOOLEAN mAdspReady;

STATIC
EFI_STATUS
PilReadFile (
  IN  EFI_FILE_PROTOCOL *Directory,
  IN  CONST CHAR16  *Name,
  OUT UINT8         **Data,
  OUT UINTN         *Size
  )
{
  EFI_FILE_PROTOCOL *File;
  EFI_FILE_INFO *Info = NULL;
  UINTN InfoSize = 0;
  EFI_STATUS Status;

  *Data = NULL;
  Status = Directory->Open (Directory, &File, (CHAR16 *)Name, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) { return Status; }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status == EFI_BUFFER_TOO_SMALL) {
    Info = AllocatePool (InfoSize);
    Status = Info == NULL ? EFI_OUT_OF_RESOURCES : File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  }
  if (!EFI_ERROR (Status)) {
    InfoSize = (UINTN)Info->FileSize;
    *Size = InfoSize;
    *Data = AllocatePool (MAX (*Size, 1));
    Status = *Data == NULL ? EFI_OUT_OF_RESOURCES : File->Read (File, Size, *Data);
    if (!EFI_ERROR (Status) && *Size != InfoSize) { Status = EFI_COMPROMISED_DATA; }
    if (EFI_ERROR (Status) && *Data != NULL) { FreePool (*Data); *Data = NULL; }
  }
  if (Info != NULL) { FreePool (Info); }
  File->Close (File);
  return Status;
}

STATIC
EFI_STATUS
AdspScm (
  IN  UINT32       SmcId,
  IN  UINT32       ParamId,
  IN  UINT64       Arg0,
  IN  UINT64       Arg1,
  IN  UINT64       Arg2
  )
{
  UINT64      Parameters[SCM_MAX_NUM_PARAMETERS] = { 0 };
  UINT64      Results[SCM_MAX_NUM_RESULTS] = { 0 };
  EFI_STATUS  Status;

  Parameters[0] = Arg0;
  Parameters[1] = Arg1;
  Parameters[2] = Arg2;
  Status        = mScm->ScmSipSysCall (mScm, SmcId, ParamId, Parameters, Results);
  return EFI_ERROR (Status) || Results[1] == 0 ? Status : EFI_DEVICE_ERROR;
}

STATIC
EFI_STATUS
PilReadSegment (
  IN EFI_FILE_PROTOCOL *Directory,
  IN CONST CHAR16      *Name,
  IN VOID              *Destination,
  IN UINTN             Size
  )
{
  EFI_FILE_PROTOCOL *File;
  EFI_STATUS Status;
  UINTN Length = Size;
  UINT8 Extra;

  Status = Directory->Open (Directory, &File, (CHAR16 *)Name, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = File->Read (File, &Length, Destination);
  if (!EFI_ERROR (Status) && Length != Size) {
    Status = EFI_COMPROMISED_DATA;
  }
  if (!EFI_ERROR (Status)) {
    Length = 1;
    Status = File->Read (File, &Length, &Extra);
    if (!EFI_ERROR (Status) && Length != 0) {
      Status = EFI_COMPROMISED_DATA;
    }
  }
  File->Close (File);
  return Status;
}

STATIC
EFI_STATUS
PilStartImage (
  IN  EFI_FILE_PROTOCOL     *Directory OPTIONAL,
  IN  CONST CHAR16          *Name,
  IN  BOOLEAN               Split,
  IN  UINT32                PasId,
  IN  UINTN                 MemBase,
  IN  UINTN                 MemSize,
  OUT EFI_PHYSICAL_ADDRESS  *RetainedMetadata OPTIONAL,
  OUT UINTN                 *RetainedPages OPTIONAL
  )
{
  CHAR16                 FileName[32];
  UINT8                  *Mdt;
  UINTN                  MdtSize;
  UINT8                  *Segment;
  CONST ADSP_ELF32_EHDR  *Ehdr;
  CONST ADSP_ELF32_PHDR  *Phdr;
  UINTN                  Index;
  UINTN                  Hash;
  UINT64                 MinAddr;
  UINT64                 MaxAddr;
  UINT64                 Reloc;
  BOOLEAN                Relocate;
  UINTN                  MetaSize;
  UINTN                  HashOffset;
  EFI_PHYSICAL_ADDRESS   Metadata = 0;
  UINTN                  Pages = 0;
  EFI_STATUS             Status;

  if (RetainedMetadata != NULL) {
    *RetainedMetadata = 0;
    *RetainedPages = 0;
  }

  UnicodeSPrint (FileName, sizeof (FileName), Split ? L"%s.mdt" : L"%s.mbn", Name);
  Status = PilReadFile (Directory, FileName, &Mdt, &MdtSize);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Ehdr = (CONST ADSP_ELF32_EHDR *)Mdt;
  if ((MdtSize < sizeof (*Ehdr)) || (ReadUnaligned32 ((CONST UINT32 *)Ehdr->Ident) != 0x464C457F) ||
      (Ehdr->Ident[4] != 1) || (Ehdr->Ident[5] != 1) || ((Ehdr->PhOff & 3) != 0) ||
      (Ehdr->PhEntSize != sizeof (ADSP_ELF32_PHDR)) || (Ehdr->PhNum < 2) ||
      ((UINT64)Ehdr->PhOff + (UINT64)Ehdr->PhNum * sizeof (ADSP_ELF32_PHDR) > MdtSize))
  {
    Status = EFI_COMPROMISED_DATA;
    goto done;
  }
  Phdr = (CONST ADSP_ELF32_PHDR *)(Mdt + Ehdr->PhOff);
  if (Phdr[0].Type == ELF_PT_LOAD) {
    Status = EFI_COMPROMISED_DATA;
    goto done;
  }

  Hash = 0;
  for (Index = 1; Index < Ehdr->PhNum; Index++) {
    if ((Phdr[Index].Flags & MDT_TYPE_MASK) == MDT_TYPE_HASH) {
      Hash = Index;
      break;
    }
  }
  if ((Hash == 0) || (Phdr[0].FileSz < (UINT64)Ehdr->PhOff + (UINT64)Ehdr->PhNum * sizeof (*Phdr))) {
    Status = EFI_COMPROMISED_DATA;
    goto done;
  }
  MetaSize = (UINTN)Phdr[0].FileSz + Phdr[Hash].FileSz;
  HashOffset = Split ? Phdr[0].FileSz : Phdr[Hash].Offset;
  if ((HashOffset < Phdr[0].FileSz) || (HashOffset > MdtSize) ||
      (Phdr[Hash].FileSz > MdtSize - HashOffset) || (Split && MetaSize != MdtSize)) {
    Status = EFI_COMPROMISED_DATA;
    goto done;
  }

  MinAddr  = MAX_UINT64;
  MaxAddr  = 0;
  Relocate = FALSE;
  for (Index = 0; Index < Ehdr->PhNum; Index++) {
    if ((Phdr[Index].Type != ELF_PT_LOAD) || ((Phdr[Index].Flags & MDT_TYPE_MASK) == MDT_TYPE_HASH) || (Phdr[Index].MemSz == 0)) {
      continue;
    }
    if ((Phdr[Index].FileSz > Phdr[Index].MemSz) || (Phdr[Index].PAddr & 3) != 0 ||
        (!Split && ((Phdr[Index].Offset > MdtSize) || (Phdr[Index].FileSz > MdtSize - Phdr[Index].Offset)))) {
      Status = EFI_COMPROMISED_DATA;
      goto done;
    }
    if ((Phdr[Index].Flags & MDT_RELOCATABLE) != 0) {
      Relocate = TRUE;
    }
    MinAddr = MIN (MinAddr, Phdr[Index].PAddr);
    MaxAddr = MAX (MaxAddr, ALIGN_VALUE ((UINT64)Phdr[Index].PAddr + Phdr[Index].MemSz, SIZE_4KB));
  }
  Reloc = Relocate ? MinAddr : MemBase;
  if ((MaxAddr <= MinAddr) || (MaxAddr - Reloc > MemSize) || (MinAddr < Reloc)) {
    Status = EFI_BAD_BUFFER_SIZE;
    goto done;
  }

  Pages    = EFI_SIZE_TO_PAGES (MetaSize);
  Metadata = 0xFFFFFFFF;
  Status   = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, Pages, &Metadata);
  if (EFI_ERROR (Status)) {
    Pages = 0;
    goto done;
  }
  CopyMem ((VOID *)(UINTN)Metadata, Mdt, Phdr[0].FileSz);
  CopyMem ((UINT8 *)(UINTN)Metadata + Phdr[0].FileSz, Mdt + HashOffset, Phdr[Hash].FileSz);
  WriteBackDataCacheRange ((VOID *)(UINTN)Metadata, MetaSize);

  Status = AdspScm (
             TZ_PIL_INIT_ID,
             TZ_PIL_INIT_ID_PARAM_ID,
             PasId,
             Metadata,
             0
             );
  if (EFI_ERROR (Status)) {
    goto done;
  }
  if (Relocate) {
    Status = AdspScm (TZ_PIL_MEM_ID, TZ_PIL_MEM_ID_PARAM_ID, PasId, MemBase, MaxAddr - MinAddr);
    if (EFI_ERROR (Status)) {
      goto done;
    }
  }

  for (Index = 0; Index < Ehdr->PhNum; Index++) {
    if ((Phdr[Index].Type != ELF_PT_LOAD) || ((Phdr[Index].Flags & MDT_TYPE_MASK) == MDT_TYPE_HASH) || (Phdr[Index].MemSz == 0)) {
      continue;
    }
    Segment = (UINT8 *)(MemBase + (UINTN)(Phdr[Index].PAddr - Reloc));
    if (Phdr[Index].FileSz != 0) {
      if (Split) {
        UnicodeSPrint (FileName, sizeof (FileName), L"%s.b%02u", Name, (UINT32)Index);
        Status = PilReadSegment (Directory, FileName, Segment, Phdr[Index].FileSz);
        if (EFI_ERROR (Status)) {
          goto done;
        }
      } else {
        CopyMem (Segment, Mdt + Phdr[Index].Offset, Phdr[Index].FileSz);
      }
    }
    ZeroMem (Segment + Phdr[Index].FileSz, Phdr[Index].MemSz - Phdr[Index].FileSz);
  }
  MemoryFence ();
  Status = AdspScm (TZ_PIL_AUTH_RESET_ID, TZ_PIL_AUTH_RESET_ID_PARAM_ID, PasId, 0, 0);

done:
  if (!EFI_ERROR (Status) && RetainedMetadata != NULL) {
    *RetainedMetadata = Metadata;
    *RetainedPages = Pages;
    Pages = 0;
  }
  if (Pages != 0) {
    gBS->FreePages (Metadata, Pages);
  }
  FreePool (Mdt);
  return Status;
}

STATIC
EFI_STATUS
AdspVoteRail (
  IN CONST CHAR8  *Name
  )
{
  UINT32      Address;
  UINT32      Offset;
  UINT32      Level;
  UINTN       Count;

  Address = CmdDbAddress (Name);
  Count   = MIN (CmdDbAuxLength (Name) / 2, 16);
  for (Level = 1; Level < Count; Level++) {
    if (CmdDbAuxWord (Name, Level) == 0) {
      Count = Level;
      break;
    }
  }
  if ((Address == 0) || (Count == 0)) {
    return EFI_NOT_FOUND;
  }
  Offset = 0;
  Level  = (UINT32)(Count - 1);
  return RpmhWrite (Address, 1, &Offset, &Level);
}

STATIC VOID
AdspInitialize (EFI_FILE_PROTOCOL *Package)
{
  EFI_STATUS Status;
  EFI_FILE_PROTOCOL *Directory;
  EFI_PHYSICAL_ADDRESS Metadata[2] = { 0 };
  UINTN Pages[2] = { 0 };

  if (mAdspReady || Package == NULL) { return; }
  Status = Package->Open (Package, &Directory, L"ADSP", EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) { return; }
  if (QmpOpen () == 0) {
    QmpSend ("{class: image, res: load_state, name: adsp, val: on}");
  }
  AdspVoteRail ("lcx.lvl");
  AdspVoteRail ("lmx.lvl");
  Status = PilStartImage (Directory, L"adsp_dtb", TRUE, ADSP_DTB_PAS_ID, ADSP_DTB_MEM_BASE, ADSP_DTB_MEM_SIZE, &Metadata[0], &Pages[0]);
  if (!EFI_ERROR (Status)) {
    Status = PilStartImage (Directory, L"adsp", TRUE, ADSP_PAS_ID, ADSP_MEM_BASE, ADSP_MEM_SIZE, &Metadata[1], &Pages[1]);
  }
  for (UINTN Image = 0; Image < ARRAY_SIZE (Pages); Image++) {
    if (Pages[Image] != 0) { gBS->FreePages (Metadata[Image], Pages[Image]); }
  }
  mAdspReady = !EFI_ERROR (Status);
  Directory->Close (Directory);
}

STATIC VOID
GpuInitialize (EFI_ACPI_SDT_PROTOCOL *Sdt, EFI_ACPI_HANDLE Root, EFI_FILE_PROTOCOL *Package)
{
  EFI_ACPI_HANDLE Name = NULL;
  EFI_ACPI_DATA_TYPE Type;
  CONST VOID *Data;
  UINTN Size;
  UINT8 Ready = 1;
  EFI_STATUS Status;

  Status = Sdt->FindPath (Root, "\\_SB_.GPU0.ZPRD", &Name);
  if (!EFI_ERROR (Status) && Name != NULL) {
    Status = Sdt->GetOption (Name, 2, &Type, &Data, &Size);
    if (!EFI_ERROR (Status) && Type == EFI_ACPI_DATA_TYPE_CHILD && Size == 1 && *(CONST UINT8 *)Data == 0 && Package != NULL &&
        !EFI_ERROR (PilStartImage (Package, L"gen80000_zap", FALSE, 13, 0x9B09A000, 0x2000, NULL, NULL))) {
      Sdt->SetOption (Name, 2, &Ready, sizeof (Ready));
    }
  }
  if (Name != NULL) { Sdt->Close (Name); }
}

STATIC EFI_STATUS
CdspShareSync (VOID)
{
  EFI_PHYSICAL_ADDRESS Address = MAX_UINT32;
  UINT64 Parameters[SCM_MAX_NUM_PARAMETERS] = { 0 };
  UINT64 Results[SCM_MAX_NUM_RESULTS] = { 0 };
  EFI_STATUS Status;
  UINT32 *Source;
  hyp_memprot_ipa_info_t *Region;
  hyp_memprot_dstVM_perm_info_t *Dest;

  if (mCdspShared) { return EFI_SUCCESS; }
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, 1, &Address);
  if (EFI_ERROR (Status)) { return Status; }
  ZeroMem ((VOID *)(UINTN)Address, EFI_PAGE_SIZE);
  Source = (UINT32 *)(UINTN)Address;
  Region = (hyp_memprot_ipa_info_t *)(UINTN)(Address + 64);
  Dest = (hyp_memprot_dstVM_perm_info_t *)(UINTN)(Address + 128);
  *Source = AC_VM_HLOS;
  Region->IPAaddr = 0x82600000;
  Region->IPAsize = 0x100000;
  Dest[0].dstVM = AC_VM_HLOS;
  Dest[0].dstVMperm = VM_PERM_RW;
  Dest[1].dstVM = 30;
  Dest[1].dstVMperm = VM_PERM_RW;
  Parameters[0] = Address + 64;
  Parameters[1] = sizeof (*Region);
  Parameters[2] = Address;
  Parameters[3] = sizeof (*Source);
  Parameters[4] = Address + 128;
  Parameters[5] = 2 * sizeof (*Dest);
  WriteBackDataCacheRange ((VOID *)(UINTN)Address, 192);
  Status = mScm->ScmSipSysCall (mScm, HYP_MEM_PROTECT_ASSIGN,
                              HYP_MEM_PROTECT_ASSIGN_PARAM_ID, Parameters, Results);
  if (!EFI_ERROR (Status) && Results[1] != 0) { Status = EFI_DEVICE_ERROR; }
  if (!EFI_ERROR (Status)) { mCdspShared = TRUE; }
  gBS->FreePages (Address, 1);
  return Status;
}

STATIC EFI_STATUS
CdspBootstrap (VOID)
{
  CONST UINTN Smem = 0x81D00000;
  CONST UINTN Toc = Smem + 0x1FF000;
  UINT32 Count = MmioRead32 (Toc + 8);
  UINTN Part = 0;
  UINT32 PartSize = 0;
  UINTN Out = 0;
  STATIC CONST UINT16 Items[] = { 432, 478, 479 };
  STATIC CONST UINT32 Sizes[] = { 340, 32, 0x4000 };
  EFI_STATUS Status = EFI_SUCCESS;

  if (MmioRead32 (Toc) != 0x434F5424 || Count > (0x1000 - 32) / 48) { return EFI_NOT_READY; }
  for (UINT32 Index = 0; Index < Count; Index++) {
    UINTN Entry = Toc + 32 + Index * 48;
    UINT16 Host0 = MmioRead16 (Entry + 12);
    UINT16 Host1 = MmioRead16 (Entry + 14);
    if (!((Host0 == 0 && Host1 == 5) || (Host0 == 5 && Host1 == 0))) { continue; }
    UINT32 Offset = MmioRead32 (Entry);
    PartSize = MmioRead32 (Entry + 4);
    if (Offset >= 0x1FF000 || PartSize < 32 || PartSize > 0x1FF000 - Offset) { return EFI_COMPROMISED_DATA; }
    Part = Smem + Offset;
    break;
  }
  if (Part == 0 || MmioRead32 (Part) != 0x54525024) { return EFI_NOT_READY; }
  BOOLEAN Locked = FALSE;
  for (UINTN Tick = 0; Tick < 10000; Tick++) {
    MmioWrite32 (0x01F43000, 1);
    if (MmioRead32 (0x01F43000) == 1) { Locked = TRUE; break; }
    gBS->Stall (1);
  }
  if (!Locked) { return EFI_TIMEOUT; }
  for (UINTN Index = 0; Index < ARRAY_SIZE (Items); Index++) {
    UINTN Found = 0;
    UINT32 End = MmioRead32 (Part + 12);
    if (End < 32 || End > PartSize) { Status = EFI_COMPROMISED_DATA; goto done; }
    for (UINT32 At = 32; At <= End - 16;) {
      UINTN Entry = Part + At;
      UINT32 Length = MmioRead32 (Entry + 4);
      UINT16 Padding = MmioRead16 (Entry + 8);
      UINT16 Header = MmioRead16 (Entry + 10);
      if (MmioRead16 (Entry) != 0xA5A5 || Padding > Length || Header > End - At - 16 ||
          Length > End - At - 16 - Header) { Status = EFI_COMPROMISED_DATA; goto done; }
      if (MmioRead16 (Entry + 2) == Items[Index]) {
        if (Length - Padding < Sizes[Index]) { Status = EFI_BAD_BUFFER_SIZE; goto done; }
        Found = Entry + 16 + Header;
        break;
      }
      At += 16 + Header + Length;
    }
    if (Found == 0) {
      UINT32 Limit = MmioRead32 (Part + 16);
      UINT32 Length = ALIGN_VALUE (Sizes[Index], 8);
      if (Limit > PartSize || End > Limit || Limit - End < 16 || Length > Limit - End - 16) {
        Status = EFI_OUT_OF_RESOURCES;
        goto done;
      }
      UINTN Entry = Part + End;
      ZeroMem ((VOID *)(Entry + 16), Length);
      MmioWrite16 (Entry, 0xA5A5);
      MmioWrite16 (Entry + 2, Items[Index]);
      MmioWrite32 (Entry + 4, Length);
      MmioWrite16 (Entry + 8, (UINT16)(Length - Sizes[Index]));
      MmioWrite16 (Entry + 10, 0);
      MmioWrite32 (Entry + 12, 0);
      MemoryFence ();
      MmioWrite32 (Part + 12, End + 16 + Length);
      Found = Entry + 16;
    }
    if (Index == 0) { Out = Found; }
  }
  ZeroMem ((VOID *)Out, 340);
  MmioWrite32 (Out, 0x504D5324);
  MmioWrite16 (Out + 8, 0);
  MmioWrite16 (Out + 10, 5);
  MmioWrite16 (Out + 12, 16);
  MmioWrite16 (Out + 14, 1);
  CopyMem ((VOID *)(Out + 20), "master-kernel", 13);
  MemoryFence ();
  MmioWrite32 (Out + 4, 0x101);
  MmioWrite32 (0x0040600C, (6U << 16) | 2);
done:
  MemoryFence ();
  MmioWrite32 (0x01F43000, 0);
  return Status;
}

STATIC BOOLEAN
CdspReady (VOID)
{
  CONST UINTN Smem = 0x81D00000;
  CONST UINTN Toc = Smem + 0x1FF000;
  UINT32 Count = MmioRead32 (Toc + 8);
  if (MmioRead32 (Toc) != 0x434F5424 || Count > (0x1000 - 32) / 48) { return FALSE; }
  for (UINT32 Index = 0; Index < Count; Index++) {
    UINTN Entry = Toc + 32 + Index * 48;
    UINT16 Host0 = MmioRead16 (Entry + 12);
    UINT16 Host1 = MmioRead16 (Entry + 14);
    if (!((Host0 == 0 && Host1 == 5) || (Host0 == 5 && Host1 == 0))) { continue; }
    UINT32 Offset = MmioRead32 (Entry);
    UINT32 Size = MmioRead32 (Entry + 4);
    if (Offset >= 0x1FF000 || Size < 32 || Size > 0x1FF000 - Offset) { return FALSE; }
    UINTN Part = Smem + Offset;
    UINT32 End = MmioRead32 (Part + 12);
    if (MmioRead32 (Part) != 0x54525024 || End < 32 || End > Size) { return FALSE; }
    for (UINT32 At = 32; At <= End - 16;) {
      UINTN Item = Part + At;
      UINT32 Length = MmioRead32 (Item + 4);
      UINT16 Padding = MmioRead16 (Item + 8);
      UINT16 Header = MmioRead16 (Item + 10);
      if (MmioRead16 (Item) != 0xA5A5 || Padding > Length || Header > End - At - 16 ||
          Length > End - At - 16 - Header) { return FALSE; }
      if (MmioRead16 (Item + 2) == 94 && Length - Padding >= 20) {
        UINTN In = Item + 16 + Header;
        UINT16 Entries = MIN (MmioRead16 (In + 14), 16);
        UINT32 PeerVersion = MmioRead32 (In + 4) & 255;
        if (MmioRead32 (In) != 0x504D5324 || MmioRead32 (In + 8) != 5 ||
            PeerVersion < 1 || PeerVersion > 2) { return FALSE; }
        for (UINT16 I = 0; I < Entries && 20U + I * 20U + 20U <= Length - Padding; I++) {
          UINTN State = In + 20 + I * 20;
          if (CompareMem ((CONST VOID *)State, "slave-kernel", 13) == 0) {
            return (MmioRead32 (State + 16) & 3) == 2;
          }
        }
      }
      At += 16 + Header + Length;
    }
    return FALSE;
  }
  return FALSE;
}

STATIC VOID
CdspInitialize (EFI_ACPI_SDT_PROTOCOL *Sdt, EFI_ACPI_HANDLE Root, EFI_FILE_PROTOCOL *Package)
{
  EFI_ACPI_HANDLE Name = NULL;
  EFI_ACPI_DATA_TYPE Type;
  CONST VOID *Data;
  UINTN Size;
  UINT8 Ready = 1;
  EFI_STATUS Status;
  EFI_FILE_PROTOCOL *Directory = NULL;
  EFI_PHYSICAL_ADDRESS Metadata[2] = { 0 };
  UINTN Pages[2] = { 0 };
  BOOLEAN Started = FALSE;

  Status = Sdt->FindPath (Root, "\\_SB_.NPU0.NRDY", &Name);
  if (!EFI_ERROR (Status)) {
    Status = Name == NULL ? EFI_NOT_FOUND : Sdt->GetOption (Name, 2, &Type, &Data, &Size);
  }
  if (EFI_ERROR (Status)) { goto done; }
  if (Type != EFI_ACPI_DATA_TYPE_CHILD || Size != 1 || *(CONST UINT8 *)Data > 1) {
    Status = EFI_COMPROMISED_DATA;
    goto done;
  }
  if (*(CONST UINT8 *)Data != 0) { goto done; }
  if (Package == NULL) { Status = EFI_NOT_FOUND; goto done; }

  Status = Package->Open (Package, &Directory, L"CDSP", EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) { goto done; }
  if (QmpOpen () != 0 || !QmpSend ("{class: image, res: load_state, name: cdsp, val: on}")) {
    Status = EFI_DEVICE_ERROR;
    goto done;
  }
  UINT32 Xo = CmdDbAddress ("xo.lvl");
  UINT32 XoOffset = 0;
  UINT32 XoEnable = 3;

  Status = Xo == 0 ? EFI_NOT_FOUND : RpmhWrite (Xo, 1, &XoOffset, &XoEnable);
  if (!EFI_ERROR (Status)) { Status = AdspVoteRail ("cx.lvl"); }
  if (!EFI_ERROR (Status)) { Status = AdspVoteRail ("mxc.lvl"); }
  if (!EFI_ERROR (Status)) { Status = AdspVoteRail ("nsp.lvl"); }
  if (EFI_ERROR (Status)) { goto done; }
  UINT32 Co0 = CmdDbAddress ("CO0");
  UINT32 Co0Enable = BIT30 | BIT29 | 1;
  Status = Co0 == 0 ? EFI_NOT_FOUND : RpmhWrite (Co0, 1, &XoOffset, &Co0Enable);
  if (EFI_ERROR (Status)) { goto done; }

  Status = CdspBootstrap ();
  if (EFI_ERROR (Status)) { goto done; }
  Status = CdspShareSync ();
  if (EFI_ERROR (Status)) { goto done; }

  Status = PilStartImage (Directory, L"cdsp_dtb", TRUE, 0x25, 0x9EB00000, 0x80000, &Metadata[0], &Pages[0]);
  if (!EFI_ERROR (Status)) {
    Status = PilStartImage (Directory, L"cdsp", TRUE, 18, 0x9D200000, 0x1900000, &Metadata[1], &Pages[1]);
    Started = !EFI_ERROR (Status);
  }
  if (!EFI_ERROR (Status)) {
    Status = EFI_TIMEOUT;
    for (UINTN Tick = 0; Tick < 5000; Tick++) {
      if (CdspReady ()) { Status = EFI_SUCCESS; break; }
      gBS->Stall (1000);
    }
  }
  if (!EFI_ERROR (Status)) { Status = Sdt->SetOption (Name, 2, &Ready, sizeof (Ready)); }
done:
  if (Started && EFI_ERROR (Status)) { AdspScm (TZ_PIL_UNLOCK_XPU_ID, TZ_PIL_UNLOCK_XPU_ID_PARAM_ID, 18, 0, 0); }
  {
    EFI_ACPI_HANDLE Error = NULL;
    UINT32 Value = (UINT32)Status;
    UINT8 Encoded[5] = { 0x0C, 0, 0, 0, 0 };
    CopyMem (Encoded + 1, &Value, sizeof (Value));
    if (!EFI_ERROR (Sdt->FindPath (Root, "\\_SB_.NPU0.NERR", &Error)) && Error != NULL) {
      Sdt->SetOption (Error, 2, Encoded, sizeof (Encoded));
      Sdt->Close (Error);
    }
  }
  for (UINTN Image = 0; Image < ARRAY_SIZE (Pages); Image++) {
    if (Pages[Image] != 0) { gBS->FreePages (Metadata[Image], Pages[Image]); }
  }
  if (Directory != NULL) { Directory->Close (Directory); }
  if (Name != NULL) { Sdt->Close (Name); }
}

VOID
FirmwareInitialize (EFI_HANDLE *FileSystems, UINTN FileSystemCount)
{
  EFI_FILE_PROTOCOL *Packages[3] = { NULL };
  EFI_FILE_PROTOCOL *Volume;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *FileSystem;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_ACPI_SDT_PROTOCOL *Sdt;
  EFI_ACPI_SDT_HEADER *Table;
  EFI_ACPI_TABLE_VERSION Version;
  EFI_ACPI_HANDLE Root;
  UINTN Key;

  if (EFI_ERROR (gBS->LocateProtocol (&gQcomScmProtocolGuid, NULL, (VOID **)&mScm))) { return; }
  for (UINTN Index = 0; Index < FileSystemCount; Index++) {
    Path = DevicePathFromHandle (FileSystems[Index]);
    if (Path == NULL || MsBootPolicyLibIsDevicePathUsb (Path) ||
        EFI_ERROR (gBS->HandleProtocol (FileSystems[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&FileSystem)) ||
        EFI_ERROR (FileSystem->OpenVolume (FileSystem, &Volume))) { continue; }
    EFI_STATUS Status = RegistryOpenPackages (Volume, Packages);
    Volume->Close (Volume);
    if (!EFI_ERROR (Status)) { break; }
  }
  AdspInitialize (Packages[0]);
  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiAcpiSdtProtocolGuid, NULL, (VOID **)&Sdt))) {
    for (UINTN Index = 0; !EFI_ERROR (Sdt->GetAcpiTable (Index, &Table, &Version, &Key)); Index++) {
      if (Table->Signature != SIGNATURE_32 ('D', 'S', 'D', 'T')) { continue; }
      if (!EFI_ERROR (Sdt->OpenSdt (Key, &Root))) {
        GpuInitialize (Sdt, Root, Packages[1]);
        CdspInitialize (Sdt, Root, Packages[2]);
        Sdt->Close (Root);
      }
      break;
    }
  }
  for (UINTN Index = 0; Index < ARRAY_SIZE (Packages); Index++) {
    if (Packages[Index] != NULL) { Packages[Index]->Close (Packages[Index]); }
  }
}
