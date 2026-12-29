/*
 * PE/COFF on-disk structures, from the public Microsoft PE Format spec:
 * https://learn.microsoft.com/windows/win32/debug/pe-format
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <stdint.h>

#define PE_MACHINE_I386   0x014c
#define PE_MACHINE_AMD64  0x8664
#define PE_MAGIC_PE32PLUS 0x020b
#define PE_FILE_DLL       0x2000

enum {
    PE_DIR_EXPORT = 0, PE_DIR_IMPORT = 1, PE_DIR_RESOURCE = 2, PE_DIR_EXCEPTION = 3,
    PE_DIR_BASERELOC = 5, PE_DIR_TLS = 9, PE_DIR_IAT = 12,
};

#define PE_SCN_MEM_EXECUTE 0x20000000u
#define PE_SCN_MEM_READ    0x40000000u
#define PE_SCN_MEM_WRITE   0x80000000u

#define PE_REL_ABSOLUTE 0
#define PE_REL_HIGHLOW  3
#define PE_REL_DIR64    10

#pragma pack(push, 1)
typedef struct {
    uint16_t Machine;
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
} pe_file_header;

typedef struct { uint32_t VirtualAddress, Size; } pe_data_dir;

typedef struct {
    uint16_t Magic;
    uint8_t  MajorLinkerVersion, MinorLinkerVersion;
    uint32_t SizeOfCode, SizeOfInitializedData, SizeOfUninitializedData;
    uint32_t AddressOfEntryPoint, BaseOfCode;
    uint64_t ImageBase;
    uint32_t SectionAlignment, FileAlignment;
    uint16_t MajorOperatingSystemVersion, MinorOperatingSystemVersion;
    uint16_t MajorImageVersion, MinorImageVersion;
    uint16_t MajorSubsystemVersion, MinorSubsystemVersion;
    uint32_t Win32VersionValue, SizeOfImage, SizeOfHeaders, CheckSum;
    uint16_t Subsystem, DllCharacteristics;
    uint64_t SizeOfStackReserve, SizeOfStackCommit, SizeOfHeapReserve, SizeOfHeapCommit;
    uint32_t LoaderFlags, NumberOfRvaAndSizes;
    pe_data_dir DataDirectory[16];
} pe_optional_header64;

typedef struct {
    char     Name[8];
    uint32_t VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData;
    uint32_t PointerToRelocations, PointerToLinenumbers;
    uint16_t NumberOfRelocations, NumberOfLinenumbers;
    uint32_t Characteristics;
} pe_section_header;

typedef struct {
    uint32_t OriginalFirstThunk, TimeDateStamp, ForwarderChain, Name, FirstThunk;
} pe_import_descriptor;

typedef struct {
    uint64_t StartAddressOfRawData, EndAddressOfRawData;
    uint64_t AddressOfIndex, AddressOfCallBacks;
    uint32_t SizeOfZeroFill, Characteristics;
} pe_tls_directory64;
#pragma pack(pop)
