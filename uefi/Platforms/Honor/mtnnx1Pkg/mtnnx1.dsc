##
#
#  Copyright (c) 2011 - 2022, ARM Limited. All rights reserved.
#  Copyright (c) 2014, Linaro Limited. All rights reserved.
#  Copyright (c) 2015 - 2020, Intel Corporation. All rights reserved.
#  Copyright (c) 2018, Bingxing Wang. All rights reserved.
#  Copyright (c) Microsoft Corporation.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
##
#
#  Nothing Phone (3a), "asteroids", SM7635. Started from OnePlus giuliaPkg (SM8650, the same Lanai UEFI branch).
#  The memory map is generated from the phone's XBL config device tree (tools/uefi/xbl-memmap-to-c.py in
#  rootstockos/iosonandng); the vendor DXEs come from the phone's own uefi partition via UEFIReader.
#

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
[Defines]
  PLATFORM_NAME                  = mtnnx1
  PLATFORM_GUID                  = 8ABED41B-8168-5215-994D-1BAE184F647F
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/mtnnx1Pkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = mtnnx1Pkg/mtnnx1.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0
  #
  # 1: the 12 GB phone, whose high DRAM bank ends 4 GiB later (Library/MemoryMapLib). `unixnu --variant 12gb-256gb` sets it.
  #
  HIGH_DRAM_12GB                 = 0

!include VolcanoPkg/VolcanoPkg.dsc.inc

[PcdsFixedAtBuild]
  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  #
  # UEFI Stack (UEFI_Stack in the memory map)
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Honor"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"mtn-nx1"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Honor X9d"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"MTN-N21"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"mtn-nx1"

  #
  # Simple Frame Buffer (Visionox rm69220, 1080x2392, video mode; Display_Reserved at 0xE3940000)
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2640
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  #
  # Platform PEI
  #
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosProcessorModel|"Snapdragon (TM) 6 Gen 4 @ 2.30 GHz"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosProcessorPartNumber|"SM6650"

[LibraryClasses]
  #
  # Memory Libraries
  #
  MemoryMapLib|mtnnx1Pkg/Library/MemoryMapLib/MemoryMapLib.inf

  #
  # QCOM Libraries
  #
  ConfigurationMapLib|mtnnx1Pkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

[Components]
  #
  # ACPI Tables
  #
  #asteroids/AcpiTables.inf

  #
  # UniXNU boot manager and XNU loader. Their packages come from the UniXNU tree (PACKAGES_PATH set by
  # `unixnu build firmware`), so this platform builds with the unixnu driver rather than build_uefi.py.
  #
  UniXNUPkg/Application/UniXNU/UniXNU.inf
  UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  DarwinBootPkg/Driver/DarwinBoot.inf

  #
  # Keys over SPMI (power = Enter, volume up/down = Up/Down) without the vendor PMIC stack; see its README.md.
  #
  mtnnx1Pkg/Drivers/ShengKeyInputDxe/ShengKeyInputDxe.inf

  #
  # DRAM and the boot image ramdisk from the bootloader's device tree (x0, kept by SEC); see its README.md.
  #
  mtnnx1Pkg/Drivers/ShengBootMemoryDxe/ShengBootMemoryDxe.inf

[LibraryClasses]
  UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf

!if $(HIGH_DRAM_12GB) == 1
[BuildOptions]
  *_*_*_CC_FLAGS = -DHIGH_DRAM_12GB
!endif
