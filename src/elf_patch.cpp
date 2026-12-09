// SPDX-License-Identifier: Apache-2.0
#include "tef668x/elf_patch.h"

#include "tef668x/file_patch.h"

namespace tef668x {
namespace {

// ELF constants (System V ABI), named here to keep the reader self-contained.
constexpr uint8_t kClass64 = 2;
constexpr uint8_t kDataLsb = 1;
constexpr uint16_t kTypeRel = 1;
constexpr size_t kEhdrSize = 64;
constexpr size_t kShdrSize = 64;
constexpr size_t kSymSize = 24;
constexpr size_t kRelaSize = 24;
constexpr size_t kRelSize = 16;
constexpr uint32_t kShtSymtab = 2;
constexpr uint32_t kShtStrtab = 3;
constexpr uint32_t kShtRela = 4;
constexpr uint32_t kShtNobits = 8;
constexpr uint32_t kShtRel = 9;
constexpr uint16_t kShnUndef = 0;
constexpr uint16_t kShnLoReserve = 0xff00;
constexpr uint8_t kSttObject = 1;

uint16_t u16(const std::vector<uint8_t>& d, size_t o) { return static_cast<uint16_t>(d[o] | (d[o + 1] << 8)); }
uint32_t u32(const std::vector<uint8_t>& d, size_t o) {
    return static_cast<uint32_t>(d[o]) | (static_cast<uint32_t>(d[o + 1]) << 8) |
           (static_cast<uint32_t>(d[o + 2]) << 16) | (static_cast<uint32_t>(d[o + 3]) << 24);
}
uint64_t u64(const std::vector<uint8_t>& d, size_t o) {
    return static_cast<uint64_t>(u32(d, o)) | (static_cast<uint64_t>(u32(d, o + 4)) << 32);
}

// True if [off, off + len) lies inside a buffer of `total` bytes, without overflow.
bool inside(uint64_t off, uint64_t len, uint64_t total) { return off <= total && len <= total - off; }

}  // namespace

bool ElfImage::open(const std::string& path, std::string& error) {
    std::vector<uint8_t> bytes;
    bool missing = false;
    if (!readSmallFile(path, kMaxFileBytes, bytes, missing, error)) return false;
    if (!parse(std::move(bytes), error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

bool ElfImage::parse(std::vector<uint8_t> bytes, std::string& error) {
    data_ = std::move(bytes);
    sections_.clear();
    symbols_.clear();
    const auto& d = data_;
    if (d.size() < kEhdrSize || d[0] != 0x7f || d[1] != 'E' || d[2] != 'L' || d[3] != 'F') {
        error = "not an ELF file";
        return false;
    }
    if (d[4] != kClass64 || d[5] != kDataLsb) {
        error = "not a 64-bit little-endian ELF file";
        return false;
    }
    if (u16(d, 16) != kTypeRel) {
        error = "not a relocatable ELF file (kernel module)";
        return false;
    }
    const uint64_t shoff = u64(d, 40);
    const uint16_t shentsize = u16(d, 58);
    const uint16_t shnum = u16(d, 60);
    if (shentsize != kShdrSize || shnum == 0 || !inside(shoff, uint64_t{shnum} * kShdrSize, d.size())) {
        error = "bad section header table";
        return false;
    }
    sections_.resize(shnum);
    for (uint16_t i = 0; i < shnum; ++i) {
        const size_t o = static_cast<size_t>(shoff) + size_t{i} * kShdrSize;
        Section& s = sections_[i];
        s.type = u32(d, o + 4);
        s.offset = u64(d, o + 24);
        s.size = u64(d, o + 32);
        s.link = u32(d, o + 40);
        s.info = u32(d, o + 44);
        s.entsize = u64(d, o + 56);
        if (s.type != kShtNobits && !inside(s.offset, s.size, d.size())) {
            error = "section " + std::to_string(i) + " outside the file";
            return false;
        }
    }
    const Section* symtab = nullptr;
    for (const auto& s : sections_) {
        if (s.type == kShtSymtab) {
            if (symtab) {
                error = "more than one symbol table";
                return false;
            }
            symtab = &s;
        }
    }
    if (!symtab) {
        error = "no symbol table (stripped module)";
        return false;
    }
    if (symtab->entsize != kSymSize || symtab->size % kSymSize != 0 || symtab->link >= sections_.size() ||
        sections_[symtab->link].type != kShtStrtab) {
        error = "bad symbol table";
        return false;
    }
    const Section& strtab = sections_[symtab->link];
    const size_t count = static_cast<size_t>(symtab->size / kSymSize);
    symbols_.reserve(count);
    for (size_t i = 1; i < count; ++i) {  // entry 0 is the null symbol
        const size_t o = static_cast<size_t>(symtab->offset) + i * kSymSize;
        const uint32_t nameOff = u32(d, o);
        if (nameOff >= strtab.size) continue;  // unnamed or broken name: never matched
        const size_t start = static_cast<size_t>(strtab.offset) + nameOff;
        const size_t limit = static_cast<size_t>(strtab.offset + strtab.size);
        size_t end = start;
        while (end < limit && d[end] != 0) ++end;
        if (end == limit) continue;  // not terminated inside the string table
        Symbol sym;
        sym.name.assign(reinterpret_cast<const char*>(&d[start]), end - start);
        sym.type = d[o + 4] & 0x0f;
        sym.shndx = u16(d, o + 6);
        sym.value = u64(d, o + 8);
        sym.size = u64(d, o + 16);
        if (!sym.name.empty()) symbols_.push_back(std::move(sym));
    }
    return true;
}

bool ElfImage::hasSymbol(const std::string& name) const {
    for (const auto& s : symbols_)
        if (s.name == name) return true;
    return false;
}

bool ElfImage::overlapsRelocation(uint16_t shndx, uint64_t start, uint64_t end) const {
    for (const auto& r : sections_) {
        if ((r.type != kShtRela && r.type != kShtRel) || r.info != shndx) continue;
        const size_t ent = r.type == kShtRela ? kRelaSize : kRelSize;
        for (uint64_t o = r.offset; o + ent <= r.offset + r.size; o += ent) {
            const uint64_t at = u64(data_, static_cast<size_t>(o));
            // A 64-bit relocation patches up to 8 bytes from `at`.
            if (at < end && (at >= start || start - at < 8)) return true;
        }
    }
    return false;
}

bool ElfImage::symbol(const std::string& name, size_t maxBytes, std::vector<uint8_t>& out,
                      std::string& error) const {
    const Symbol* found = nullptr;
    for (const auto& s : symbols_) {
        if (s.name != name) continue;
        if (found) {
            error = "symbol " + name + " is not unique";
            return false;
        }
        found = &s;
    }
    if (!found) {
        error = "symbol " + name + " not found";
        return false;
    }
    const Symbol& s = *found;
    if (s.shndx == kShnUndef || s.shndx >= kShnLoReserve || s.shndx >= sections_.size()) {
        error = "symbol " + name + " is not defined in a section";
        return false;
    }
    if (s.type != kSttObject) {
        error = "symbol " + name + " is not a data object";
        return false;
    }
    if (s.size == 0 || s.size > maxBytes) {
        error = "symbol " + name + " has size " + std::to_string(s.size) + " (limit " + std::to_string(maxBytes) +
                ")";
        return false;
    }
    const Section& sec = sections_[s.shndx];
    if (sec.type == kShtNobits) {
        error = "symbol " + name + " has no bytes in the file";
        return false;
    }
    if (!inside(s.value, s.size, sec.size)) {
        error = "symbol " + name + " lies outside its section";
        return false;
    }
    if (overlapsRelocation(s.shndx, s.value, s.value + s.size)) {
        error = "symbol " + name + " overlaps a relocation";
        return false;
    }
    const size_t from = static_cast<size_t>(sec.offset + s.value);
    out.assign(data_.begin() + static_cast<std::ptrdiff_t>(from),
               data_.begin() + static_cast<std::ptrdiff_t>(from + s.size));
    return true;
}

std::vector<PatchSymbols> defaultModulePatchSymbols() {
    // Table names in the stock module, needed to find the tables (interoperability).
    return {
        {102, "PatchByteValues", "LutByteValues"},
        {205, "PatchByteValues205", "LutByteValues205"},
    };
}

bool ModulePatchProvider::load(int version, PatchSet& out, std::string& error) {
    const PatchSymbols* names = nullptr;
    for (const auto& s : symbols_)
        if (s.version == version) names = &s;
    if (!names) {
        error = "no patch for version " + std::to_string(version) + " in module tables";
        return false;
    }
    ElfImage elf;
    if (!elf.open(path_, error)) return false;
    PatchSet set;
    set.version = version;
    if (!elf.symbol(names->patch, kMaxTableBytes, set.patch, error)) {
        error = path_ + ": " + error;
        return false;
    }
    if (!names->lut.empty() && !elf.symbol(names->lut, kMaxTableBytes, set.lut, error)) {
        error = path_ + ": " + error;
        return false;
    }
    out = std::move(set);
    return true;
}

}  // namespace tef668x
