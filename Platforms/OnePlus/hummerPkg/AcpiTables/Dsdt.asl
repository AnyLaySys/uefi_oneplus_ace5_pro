#define GPU_IRQ(n) Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { n }

#define TEMP_ZONE(id, label, sensor) ThermalZone (id) { Name (_STR, Unicode (label)) Name (_DEP, Package () { THRM }) Method (_TMP, 0) { Return (\_SB.THRM.sensor) } }

DefinitionBlock ("", "DSDT", 2, "ONEPLS", "HUMMER  ", 3)
{
    Scope (\_SB)
    {
        OperationRegion (QCLK, SystemMemory, 0x00152008, 4)
        Field (QCLK, DWordAcc, NoLock, Preserve) { QVEN, 32 }
        Method (VOTE, 2, Serialized)
        {
            If (Arg1) { QVEN |= Arg0 }
            Else { QVEN &= ~Arg0 }
            Return (Zero)
        }

        Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, 0) }
        Device (CPU1) { Name (_HID, "ACPI0007") Name (_UID, 1) }
        Device (CPU2) { Name (_HID, "ACPI0007") Name (_UID, 2) }
        Device (CPU3) { Name (_HID, "ACPI0007") Name (_UID, 3) }
        Device (CPU4) { Name (_HID, "ACPI0007") Name (_UID, 4) }
        Device (CPU5) { Name (_HID, "ACPI0007") Name (_UID, 5) }
        Device (CPU6) { Name (_HID, "ACPI0007") Name (_UID, 6) }
        Device (CPU7) { Name (_HID, "ACPI0007") Name (_UID, 7) }

        Device (CPWR)
        {
            Name (_HID, "HMRC8750")
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x16430000, 0x00005000)
                Memory32Fixed (ReadWrite, 0x0C228000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x0C229000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 58 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 803 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 804 }
            })
        }

        OperationRegion (KPDC, SystemMemory, 0x0B220000, 0x1004)
        Field (KPDC, DWordAcc, NoLock, Preserve)
        {
            Offset (0x10), KBEN, 32,
            Offset (0x114), KCFG, 32,
            Offset (0x1000), KVER, 32
        }
        Name (PUSR, Zero)
        Method (PDEN, 2, Serialized)
        {
            If (Arg1)
            {
                PUSR |= Arg0
                KCFG = (KCFG & 0xFFFFFFF8) | 4
                If ((KVER & 0xFFFFFF00) >= 0x30200) { KCFG |= 8 }
                Else { KBEN |= 2 }
            }
            Else
            {
                PUSR &= ~Arg0
                If (!PUSR)
                {
                    If ((KVER & 0xFFFFFF00) >= 0x30200) { KCFG &= 0xFFFFFFF7 }
                    Else { KBEN &= 0xFFFFFFFD }
                }
            }
        }

        Device (THRM)
        {
            Name (_HID, "HMRH8750")
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0C22A000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x0C22B000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 805 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 806 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, SharedAndWake) { 778 }
            })
            Method (_PS0, 0, Serialized) { \_SB.PDEN (2, One) }
            Method (_PS3, 0, Serialized) { \_SB.PDEN (2, Zero) }
            Method (TUPD, 1, Serialized)
            {
                If (Arg0 & 1) { Notify (\_SB.TZCP, 0x80) }
                If (Arg0 & 2) { Notify (\_SB.TZGP, 0x80) }
                If (Arg0 & 4) { Notify (\_SB.TZNP, 0x80) }
                If (Arg0 & 8) { Notify (\_SB.TZDD, 0x80) }
                If (Arg0 & 16) { Notify (\_SB.TZSK, 0x80) }
                If (Arg0 & 32) { Notify (\_SB.TZUS, 0x80) }
                Return (Zero)
            }
            OperationRegion (TSNS, 0x80, Zero, 24)
            Field (TSNS, DWordAcc, NoLock, Preserve)
            {
                TCP0, 32, TGP0, 32, TNP0, 32, TDDR, 32, TSKN, 32, TUSB, 32
            }
        }

        TEMP_ZONE (TZCP, "CPU", TCP0)
        TEMP_ZONE (TZGP, "GPU", TGP0)
        TEMP_ZONE (TZNP, "NPU", TNP0)
        TEMP_ZONE (TZDD, "DDR", TDDR)
        TEMP_ZONE (TZSK, "Skin", TSKN)
        TEMP_ZONE (TZUS, "USB", TUSB)

        Device (SKIN) { Name (_HID, "HMRS0004") Name (_DEP, Package () { THRM }) Name (_CCA, 0) }
        Device (BTMP) { Name (_HID, "HMRS0005") Name (_DEP, Package () { THRM }) Name (_CCA, 0) }

        Device (DDR0)
        {
            Name (_HID, "HMRD8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x240B3300, 0x00000400)
                Memory32Fixed (ReadWrite, 0x240B7300, 0x00000400)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 613 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 37 }
            })
        }

        Device (SMM0)
        {
            Name (_HID, "HMRI8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x15000000, 0x00100000)
            })
        }

        Device (MSS0)
        {
            Name (_HID, "HMRM8750")
            Name (_UID, 0)
            Name (_CCA, 1)
        }

        Device (WWAN)
        {
            Name (_HID, "HMRW8750")
            Name (_UID, 0)
            Name (_CCA, 1)
        }

        Device (CAM0)
        {
            Name (_HID, "HMRC0906")
            Name (CQST, 0xFF)
            Method (QSST, 0, NotSerialized) { Return (CQST) }
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0ADE0000, 0x00020000)
                Memory32Fixed (ReadWrite, 0x01760000, 0x00006000)
                Memory32Fixed (ReadWrite, 0x0AC7B000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x0ADB3000, 0x00002000)
                Memory32Fixed (ReadWrite, 0x0AD27000, 0x00003000)
                Memory32Fixed (ReadWrite, 0x0AC86000, 0x00010000)
                Memory32Fixed (ReadWrite, 0x0AC04000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x0AD90000, 0x00009000)
            })
        }

        Device (KEYS)
        {
            Name (_HID, "HMRK0001")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_S0W, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0F150000, 0x00002000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, SharedAndWake) { 778 }
            })
            Method (_PS0, 0, Serialized) { \_SB.PDEN (One, One) }
            Method (_PS3, 0, Serialized) { \_SB.PDEN (One, Zero) }
        }

        Device (WLN0)
        {
            Name (_HID, "HMRW7861")
            Name (_UID, 0)
            Name (_CCA, 1)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x40400000, 0x00200000)
                Memory32Fixed (ReadWrite, 0x40100000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x40000000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x01C00000, 0x00003000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    173
                }
            })
        }

        Device (UFS0)
        {
            Name (_HID, "QCOM24A5")
            Name (_UID, 0)
            Name (_CCA, 1)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x01D84000, 0x1C000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    297
                }
            })

            Device (DEV0)
            {
                Name (_ADR, 8)
                Name (_RMV, 0)
            }
        }

#include "Jv0301.asi"

        Device (TPD0)
        {
            Name (_HID, "SYNA3910")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00A90000, 0x00004000)
                Memory32Fixed (ReadWrite, 0x00A14000, 0x00004000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 652 }
            })
            Method (QVOT, 1, NotSerialized) { Return (\_SB.VOTE (Arg0, One)) }
        }

        Device (ALS0) { Name (_HID, "HMRS0001") Name (_UID, 0) Name (_CCA, 0) }
        Device (SEN0) { Name (_HID, "HMRS0002") Name (_UID, 0) Name (_CCA, 0) }
        Device (HALL) { Name (_HID, "HMRS0003") Name (_UID, 0) Name (_CCA, 0) }

        Device (NPU0)
        {
            Name (_HID, "HMRN8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (NRDY, 0)
            Name (NERR, 0xFFFFFFFF)
            Method (QSTA, 0, NotSerialized) { Return (NRDY) }
            Method (QERR, 0, NotSerialized) { Return (NERR) }
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x81D00000, 0x00200000)
                Memory32Fixed (ReadWrite, 0x01F43000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x00406000, 0x00001000)
            })
        }

        Device (SPK0)
        {
            Name (_HID, "HMRS9177")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00990000, 0x00004000)
                Interrupt (ResourceConsumer, Edge, ActiveHigh, Exclusive) { 651 }
                Memory32Fixed (ReadWrite, 0x06CA0000, 0x00007000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 170 }
            })
            Method (QVOT, 1, NotSerialized) { Return (\_SB.VOTE (Arg0, One)) }
        }

        Device (IR0)
        {
            Name (_HID, "HMRI0001")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00A94000, 0x00004000)
                Memory32Fixed (ReadWrite, 0x0F135000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x00A18000, 0x00004000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 313 }
            })
            OperationRegion (RCLK, SystemMemory, 0x00118508, 0x28)
            Field (RCLK, DWordAcc, NoLock, Preserve)
            {
                RHST, 32,
                Offset (0x10), RCMD, 32, RCFG, 32,
                Offset (0x24), RDFS, 32
            }
            Method (_PS0, 0, Serialized)
            {
                RDFS &= 0xFFFFFFFE
                \_SB.VOTE (0x083C0000, One)
                RCFG = 0x00100001
                RCMD |= One
                Local0 = 100
                While ((RCMD & One) && Local0) { Sleep (One) Local0-- }
                Local0 = 100
                While ((RHST & 0x80000000) && Local0) { Sleep (One) Local0-- }
            }
            Method (_PS3, 0, Serialized) { \_SB.VOTE (0x08000000, Zero) }
        }

        Device (NFC0)
        {
            Name (_HID, "NXP0220")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00A80000, 0x00004000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 657 }
            })
            OperationRegion (GCC0, SystemMemory, 0x00118004, 0x18)
            Field (GCC0, DWordAcc, NoLock, Preserve)
            {
                GHST, 32,
                Offset (0x10), GCMD, 32, GCFG, 32
            }
            OperationRegion (GPIO, SystemMemory, 0x0F120000, 0x3008)
            Field (GPIO, DWordAcc, NoLock, Preserve)
            {
                SDAC, 32,
                Offset (0x1000), SCLC, 32,
                Offset (0x2000), VENC, 32, VENO, 32,
                Offset (0x3000), CLKC, 32
            }
            OperationRegion (GIRQ, SystemMemory, 0x0F14B000, 0x0C)
            Field (GIRQ, DWordAcc, NoLock, Preserve)
            {
                IRQC, 32,
                Offset (8), IRQE, 32
            }
            OperationRegion (PDC0, SystemMemory, 0x0B220000, 0x1004)
            Field (PDC0, DWordAcc, NoLock, Preserve)
            {
                Offset (0x1C), PBEN, 32,
                Offset (0x2D8), PCFG, 32,
                Offset (0x1000), PVER, 32
            }
            Method (_PS0, 0, Serialized)
            {
                \_SB.VOTE (0x00700000, One)
                GCFG = 0x00100001
                GCMD |= One
                Local0 = 100
                While ((GCMD & One) && Local0)
                {
                    Sleep (One)
                    Local0--
                }
                Local0 = 100
                While ((GHST & 0x80000000) && Local0)
                {
                    Sleep (One)
                    Local0--
                }
                SDAC = (SDAC & 0xFFFFDC00) | 0x3007
                SCLC = (SCLC & 0xFFFFDC00) | 0x3007
                CLKC &= 0xFFFFDC00
                IRQC = (IRQC & 0xFFFFDC00) | One
                VENO = Zero
                VENC = (VENC & 0xFFFFDC00) | 0x200
                Sleep (10)
                VENO = 2
                Sleep (10)
                IRQE = (IRQE & 0xFFFFFFFE) | 0x80
                PCFG = (PCFG & 0xFFFFFFF8) | 4
                If ((PVER & 0xFFFFFF00) >= 0x30200)
                {
                    PCFG |= 8
                }
                Else
                {
                    PBEN |= 0x00040000
                }
            }
            Method (_PS3, 0, Serialized)
            {
                If ((PVER & 0xFFFFFF00) >= 0x30200)
                {
                    PCFG &= 0xFFFFFFF7
                }
                Else
                {
                    PBEN &= 0xFFFBFFFF
                }
                VENO = Zero
                \_SB.VOTE (0x00400000, Zero)
            }
        }

        Device (BTH0)
        {
            Name (_HID, "HMRB7861")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00898000, 0x00004000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    493
                }
            })
        }

        Device (UCM0)
        {
            Name (_HID, "HMRU0001")
            Name (_UID, Zero)
            Name (_DEP, Package () { SPK0 })
        }

        Device (URS0)
        {
            Name (_HID, "HMRU8750")
            Name (_CID, "PNP0CA1")
            Name (_UID, Zero)
            Name (_CCA, One)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0A600000, 0x0000D93C)
                Memory32Fixed (ReadWrite, 0x0A6F8810, 4)
            })

            OperationRegion (UCLK, SystemMemory, 0x00139000, 0x90)
            Field (UCLK, DWordAcc, NoLock, Preserve)
            {
                Offset (0x08), , 16, PWUP, 1,
                Offset (0x18), , 31, CHLT, 1,
                Offset (0x8C), , 31, AHLT, 1
            }
            Method (_STA, 0, NotSerialized)
            {
                If (PWUP && !CHLT && !AHLT) { Return (0x0F) }
                Return (Zero)
            }

            Name (UIRQ, ResourceTemplate ()
            {
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 165 }
            })
            Device (USB0)
            {
                Name (_ADR, Zero)
                Method (_CRS, 0, NotSerialized) { Return (UIRQ) }
            }
            Device (UFN0)
            {
                Name (_ADR, One)
                Method (_CRS, 0, NotSerialized) { Return (UIRQ) }
                Name (_UPC, Package () { 0xFF, 0x08, Zero, Zero })
                Name (_PLD, Package () { Buffer (0x14) { 0x82, 0, 0, 0, 0, 0, 0, 0, 0x49, 0x01 } })
            }
        }

        Device (GPU0)
        {
            Name (_HID, "HMRG0830")
            Name (_UID, 0)
            Name (_CCA, 1)
            Name (ZPRD, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x03D00000, 0x000E0000)
                GPU_IRQ (332)
                GPU_IRQ (336)
                GPU_IRQ (337)
                GPU_IRQ (706)
                GPU_IRQ (710)
                GPU_IRQ (711)
                GPU_IRQ (115)
            })
            Method (_STA, 0, NotSerialized)
            {
                Return (ZPRD * 0x0F)
            }
        }

        Device (BAT0)
        {
            Name (_HID, "HMRB0001")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0F142000, 0x00002000)
                Memory32Fixed (ReadWrite, 0x00984000, 0x00004000)
                Memory32Fixed (ReadOnly, 0x00117020, 0x0000001C)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 497 }
            })
            OperationRegion (BCLK, SystemMemory, 0x00117020, 0x1C)
            Field (BCLK, DWordAcc, NoLock, Preserve)
            {
                BHST, 32, BCMD, 32, BCFG, 32
            }
            Method (_PS0, 0, Serialized)
            {
                \_SB.VOTE (0x0980, One)
                BCFG = One
                BCMD |= One
                Local0 = 500
                While ((BCMD & One) && Local0) { Stall (One) Local0-- }
                Local0 = 200
                While ((BHST & 0x80000000) && Local0) { Stall (One) Local0-- }
            }
            Method (_PS3, 0, Serialized) { \_SB.VOTE (0x0800, Zero) }
        }
    }
}
