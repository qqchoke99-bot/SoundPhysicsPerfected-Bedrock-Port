#pragma once

// Live-memory RTTI walk used to find a virtual function in a loaded Bedrock
// library. The preloader's vtable helper (pl/memory/Vtable.cpp) gets section
// addresses from GlossGetLibSection, whose implementation is not in the pinned
// source tree. Offline, a walk over an unrelocated image finds nothing (the
// .data.rel.ro pointers are only filled in by R_AARCH64_RELATIVE relocations),
// which matches the device's vtable=0x0. Whether the device failure comes from
// this path is NOT confirmed. This helper takes section addresses from the ELF
// section table read from disk, then walks the relocated image at the module's
// load base from dl_iterate_phdr, so it does not depend on Gloss.
//
// Everything here is fail-closed: any short read or missing structure returns 0.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <elf.h>

namespace spp_bedrock::live {

// Reads `n` bytes at file offset `off`. Returns false on any short read.
using ReadAtFn = bool (*)(void *ctx, std::uint64_t off, void *dst, std::size_t n);

struct SectionRange {
    std::uint64_t addr = 0; // link-time virtual address (add the load base)
    std::size_t size = 0;
    bool found = false;
};

struct SectionTable {
    SectionRange rodata;
    SectionRange dataRelRo;
};

// Reads the ELF64 section table and extracts `.rodata` and `.data.rel.ro`.
inline bool readSectionTable(ReadAtFn read, void *ctx, SectionTable &out) {
    Elf64_Ehdr eh{};
    if (!read(ctx, 0, &eh, sizeof(eh)))
        return false;
    if (std::memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 || eh.e_ident[EI_CLASS] != ELFCLASS64 ||
        eh.e_shentsize != sizeof(Elf64_Shdr) || eh.e_shnum == 0 || eh.e_shstrndx >= eh.e_shnum ||
        eh.e_shnum > 4096)
        return false;

    std::vector<Elf64_Shdr> sh(eh.e_shnum);
    if (!read(ctx, eh.e_shoff, sh.data(), sh.size() * sizeof(Elf64_Shdr)))
        return false;

    const Elf64_Shdr &names = sh[eh.e_shstrndx];
    if (names.sh_size == 0 || names.sh_size > (1u << 20))
        return false;
    std::vector<char> strtab(names.sh_size);
    if (!read(ctx, names.sh_offset, strtab.data(), strtab.size()))
        return false;

    for (const auto &s : sh) {
        if (s.sh_name >= strtab.size())
            continue;
        const std::string_view name(strtab.data() + s.sh_name, strtab.size() - s.sh_name);
        const auto end = name.find('\0');
        const std::string_view sectionName = name.substr(0, end);
        if (sectionName == ".rodata") {
            out.rodata = {s.sh_addr, static_cast<std::size_t>(s.sh_size), true};
        } else if (sectionName == ".data.rel.ro") {
            out.dataRelRo = {s.sh_addr, static_cast<std::size_t>(s.sh_size), true};
        }
    }
    return out.rodata.found && out.dataRelRo.found;
}

namespace detail {

inline bool readPtr(const std::uint8_t *base, std::size_t size, std::size_t off, std::uintptr_t &value) {
    if (off > size || size - off < sizeof(std::uintptr_t))
        return false;
    std::memcpy(&value, base + off, sizeof(value));
    return true;
}

} // namespace detail

// Walks `_ZTS<class>` -> `_ZTI<class>` -> primary `_ZTV<class>` in the live image
// at `base` and returns the value stored in vtable `slot` (0 on failure).
// `className` is the Itanium source name, e.g. "14ClientInstance".
inline std::uintptr_t resolvePrimaryVtableSlot(std::uintptr_t base, const SectionTable &sections,
                                               std::string_view className, std::size_t slot) {
    if (base == 0 || !sections.rodata.found || !sections.dataRelRo.found || className.empty())
        return 0;

    // 1) Typeinfo name string in .rodata (NUL-terminated, as stored by the compiler).
    const auto *rodata = reinterpret_cast<const char *>(base + sections.rodata.addr);
    const std::string needle = std::string(className) + '\0';
    const std::string_view rodataView(rodata, sections.rodata.size);
    const auto namePos = rodataView.find(needle);
    if (namePos == std::string_view::npos)
        return 0;
    const std::uintptr_t nameAddr = base + sections.rodata.addr + namePos;

    // 2) Typeinfo object in .data.rel.ro whose name pointer is `nameAddr`.
    const auto *drr = reinterpret_cast<const std::uint8_t *>(base + sections.dataRelRo.addr);
    const std::size_t drrSize = sections.dataRelRo.size;
    std::uintptr_t typeInfo = 0;
    for (std::size_t off = sizeof(std::uintptr_t); off + sizeof(std::uintptr_t) <= drrSize;
         off += sizeof(std::uintptr_t)) {
        std::uintptr_t value = 0;
        if (!detail::readPtr(drr, drrSize, off, value))
            break;
        if (value == nameAddr) {
            typeInfo = base + sections.dataRelRo.addr + off - sizeof(std::uintptr_t);
            break;
        }
    }
    if (typeInfo == 0)
        return 0;

    // 3) Primary vtable: typeinfo pointer preceded by offset_to_top == 0.
    //    (A secondary base-subobject vtable has a non-zero offset_to_top and is skipped.)
    for (std::size_t off = sizeof(std::uintptr_t); off + sizeof(std::uintptr_t) <= drrSize;
         off += sizeof(std::uintptr_t)) {
        std::uintptr_t value = 0;
        std::uintptr_t offsetToTop = 0;
        if (!detail::readPtr(drr, drrSize, off, value) || value != typeInfo)
            continue;
        if (!detail::readPtr(drr, drrSize, off - sizeof(std::uintptr_t), offsetToTop) || offsetToTop != 0)
            continue;
        const std::size_t addressPoint = off + sizeof(std::uintptr_t);
        const std::size_t slotOff = addressPoint + slot * sizeof(std::uintptr_t);
        std::uintptr_t fn = 0;
        if (detail::readPtr(drr, drrSize, slotOff, fn) && fn != 0)
            return fn;
    }
    return 0;
}

} // namespace spp_bedrock::live
