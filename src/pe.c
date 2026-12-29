/*
 * PE64 image loader.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include "pe.h"
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

struct nt_image nt_main_image;

#define FAIL(...) do { fprintf(stderr, "ntrun: " __VA_ARGS__); fputc('\n', stderr); goto fail; } while (0)

static int read_file(const char *path, uint8_t **out, size_t *len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) < 0) { close(fd); return -1; }
    uint8_t *buf = malloc(st.st_size ? st.st_size : 1);
    size_t got = 0;
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + got, st.st_size - got);
        if (r <= 0) { free(buf); close(fd); return -1; }
        got += r;
    }
    close(fd);
    *out = buf; *len = got;
    return 0;
}

static int section_prot(uint32_t ch)
{
    int p = 0;
    if (ch & PE_SCN_MEM_READ)    p |= PROT_READ;
    if (ch & PE_SCN_MEM_WRITE)   p |= PROT_READ | PROT_WRITE;
    if (ch & PE_SCN_MEM_EXECUTE) p |= PROT_READ | PROT_EXEC;
    return p ? p : PROT_READ;
}

static int apply_relocations(uint8_t *base, size_t size, pe_data_dir dir, int64_t delta)
{
    if (dir.VirtualAddress + (uint64_t)dir.Size > size) return -1;
    uint8_t *p = base + dir.VirtualAddress, *end = p + dir.Size;
    while (p + 8 <= end) {
        uint32_t page  = *(uint32_t *)p;
        uint32_t bsize = *(uint32_t *)(p + 4);
        if (bsize < 8 || p + bsize > end) break;
        uint16_t *e = (uint16_t *)(p + 8);
        size_t n = (bsize - 8) / 2;
        for (size_t i = 0; i < n; i++) {
            unsigned type = e[i] >> 12, off = e[i] & 0xfff;
            if ((uint64_t)page + off + 8 > size && type != PE_REL_ABSOLUTE) return -1;
            uint8_t *t = base + page + off;
            switch (type) {
            case PE_REL_ABSOLUTE: break;
            case PE_REL_DIR64:    *(uint64_t *)t += delta; break;
            case PE_REL_HIGHLOW:  *(uint32_t *)t += (uint32_t)delta; break;
            default:
                fprintf(stderr, "ntrun: unsupported relocation type %u\n", type);
                return -1;
            }
        }
        p += bsize;
    }
    return 0;
}

static int resolve_imports(uint8_t *base, size_t size, pe_data_dir dir, int list, int *missing)
{
    if (!dir.Size) return 0;
    if (dir.VirtualAddress + (uint64_t)dir.Size > size) return -1;
    for (pe_import_descriptor *d = (void *)(base + dir.VirtualAddress); d->Name; d++) {
        const char *dllname = (const char *)base + d->Name;
        const struct nt_dll *dll = nt_find_dll(dllname);
        uint64_t *lookup = (uint64_t *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        uint64_t *iat    = (uint64_t *)(base + d->FirstThunk);
        if (list) printf("%s%s\n", dllname, dll ? "" : "   (DLL not provided by NTBridge)");

        for (; *lookup; lookup++, iat++) {
            uint64_t entry = *lookup;
            char ordname[32];
            const char *name;
            void *addr = NULL;
            if (entry & (1ULL << 63)) {
                snprintf(ordname, sizeof ordname, "#%u", (unsigned)(entry & 0xffff));
                name = strdup(ordname);
            } else {
                name = (const char *)base + (entry & 0x7fffffff) + 2; /* skip hint */
                if (dll) addr = nt_find_export(dll, name);
            }
            if (list) printf("   %s %s\n", addr ? "[ok]" : "[--]", name);
            if (!addr) {
                (*missing)++;
                addr = nt_make_unimplemented_stub(dllname, name);
            }
            *iat = (uint64_t)addr;
        }
    }
    return 0;
}

int nt_load_image(const char *path, struct nt_image *img, int flags)
{
    uint8_t *file = NULL, *base = MAP_FAILED;
    size_t flen = 0, size = 0;

    if (read_file(path, &file, &flen) < 0) { perror(path); return -1; }

    if (flen < 0x40 || file[0] != 'M' || file[1] != 'Z')
        FAIL("%s: not a Windows executable (no MZ header)", path);
    uint32_t lfanew = *(uint32_t *)(file + 0x3c);
    if ((uint64_t)lfanew + 4 + sizeof(pe_file_header) > flen || memcmp(file + lfanew, "PE\0\0", 4))
        FAIL("%s: missing PE signature", path);

    pe_file_header *fh = (void *)(file + lfanew + 4);
    if (fh->Machine == PE_MACHINE_I386)
        FAIL("%s: 32-bit (x86) Windows programs aren't supported yet - x64 only for now", path);
    if (fh->Machine != PE_MACHINE_AMD64)
        FAIL("%s: unsupported machine type 0x%04x", path, fh->Machine);
    if (fh->Characteristics & PE_FILE_DLL)
        FAIL("%s: this is a DLL, not an EXE", path);

    pe_optional_header64 *oh = (void *)(fh + 1);
    if ((uint8_t *)oh + sizeof *oh > file + flen || oh->Magic != PE_MAGIC_PE32PLUS)
        FAIL("%s: bad optional header", path);

    pe_section_header *sec = (void *)((uint8_t *)oh + fh->SizeOfOptionalHeader);
    if ((uint8_t *)(sec + fh->NumberOfSections) > file + flen)
        FAIL("%s: truncated section table", path);

    /* Reserve the whole image, preferably at the address it was linked for. */
    size = oh->SizeOfImage;
    if (!(flags & NT_LOAD_FORCE_RELOC)) {
        base = mmap((void *)oh->ImageBase, size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (base != MAP_FAILED && base != (uint8_t *)oh->ImageBase) { munmap(base, size); base = MAP_FAILED; }
    }
    if (base == MAP_FAILED)
        base = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) FAIL("cannot map %zu bytes for image", size);

    memcpy(base, file, oh->SizeOfHeaders < flen ? oh->SizeOfHeaders : flen);
    for (int i = 0; i < fh->NumberOfSections; i++) {
        pe_section_header *s = &sec[i];
        size_t n = s->SizeOfRawData;
        if (s->VirtualSize && s->VirtualSize < n) n = s->VirtualSize;
        if ((uint64_t)s->VirtualAddress + n > size) FAIL("section %.8s out of bounds", s->Name);
        if (s->PointerToRawData >= flen) n = 0;
        else if (s->PointerToRawData + n > flen) n = flen - s->PointerToRawData;
        memcpy(base + s->VirtualAddress, file + s->PointerToRawData, n);
    }

    int64_t delta = (int64_t)((uint64_t)base - oh->ImageBase);
    if (delta) {
        pe_data_dir rd = oh->DataDirectory[PE_DIR_BASERELOC];
        if (!rd.Size) FAIL("image can't load at 0x%llx and has no relocations", (unsigned long long)oh->ImageBase);
        if (apply_relocations(base, size, rd, delta) < 0) FAIL("bad relocation data");
        NT_LOG("relocated image by %+lld bytes\n", (long long)delta);
    }

    img->missing_imports = 0;
    if (resolve_imports(base, size, oh->DataDirectory[PE_DIR_IMPORT],
                        flags & NT_LOAD_LIST_IMPORTS, &img->missing_imports) < 0)
        FAIL("bad import table");

    pe_data_dir td = oh->DataDirectory[PE_DIR_TLS];
    img->has_tls = 0;
    if (td.Size && td.VirtualAddress + sizeof(pe_tls_directory64) <= size) {
        pe_tls_directory64 *t = (void *)(base + td.VirtualAddress);
        img->has_tls          = 1;
        img->tls_start        = t->StartAddressOfRawData;
        img->tls_end          = t->EndAddressOfRawData;
        img->tls_index_va     = t->AddressOfIndex;
        img->tls_callbacks_va = t->AddressOfCallBacks;
        img->tls_zerofill     = t->SizeOfZeroFill;
    }

    /* Real page protections, when sections are page aligned. */
    if (oh->SectionAlignment >= 4096) {
        mprotect(base, 4096, PROT_READ);
        for (int i = 0; i < fh->NumberOfSections; i++) {
            if (sec[i].VirtualAddress >= size) continue;
            size_t vs = sec[i].VirtualSize ? sec[i].VirtualSize : sec[i].SizeOfRawData;
            vs = (vs + 4095) & ~(size_t)4095;
            if (sec[i].VirtualAddress + vs > size) vs = size - sec[i].VirtualAddress;
            if (vs) mprotect(base + sec[i].VirtualAddress, vs, section_prot(sec[i].Characteristics));
        }
    } else {
        mprotect(base, size, PROT_READ | PROT_WRITE | PROT_EXEC);
    }

    img->base      = base;
    img->size      = size;
    img->entry_rva = oh->AddressOfEntryPoint;
    img->subsystem = oh->Subsystem;
    NT_LOG("loaded %s at %p (%zu KiB, %d sections, %d unimplemented imports)\n",
           path, (void *)base, size / 1024, fh->NumberOfSections, img->missing_imports);
    free(file);
    return 0;

fail:
    if (base != MAP_FAILED) munmap(base, size);
    free(file);
    return -1;
}
