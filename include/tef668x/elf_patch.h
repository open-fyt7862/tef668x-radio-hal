// SPDX-License-Identifier: Apache-2.0
// Reads the start-up patch from the stock tuner kernel module at runtime.
// The module is opened read-only as a data file: it is never loaded, mapped
// executable or written. Only named data tables are copied, into memory.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "tef668x/patch.h"

namespace tef668x {

// Minimal reader for 64-bit little-endian relocatable ELF files (kernel
// modules). It looks up data symbols in `.symtab` and returns their
// bytes. A symbol is refused when it is undefined, not unique, lies outside
// its section, sits in a section with no file bytes, or overlaps a relocation
// (its bytes in the file would then be incomplete).
class ElfImage {
public:
    // Files larger than this are refused.
    static constexpr size_t kMaxFileBytes = 16 * 1024 * 1024;

    bool open(const std::string& path, std::string& error);
    bool parse(std::vector<uint8_t> bytes, std::string& error);

    // Copies the bytes of data symbol `name` into `out`. A symbol larger than
    // `maxBytes` is refused.
    bool symbol(const std::string& name, size_t maxBytes, std::vector<uint8_t>& out, std::string& error) const;
    bool hasSymbol(const std::string& name) const;

private:
    struct Section {
        uint32_t type = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        uint32_t link = 0;
        uint32_t info = 0;
        uint64_t entsize = 0;
    };
    struct Symbol {
        std::string name;
        uint64_t value = 0;
        uint64_t size = 0;
        uint16_t shndx = 0;
        uint8_t type = 0;
    };
    bool overlapsRelocation(uint16_t shndx, uint64_t start, uint64_t end) const;

    std::vector<uint8_t> data_;
    std::vector<Section> sections_;
    std::vector<Symbol> symbols_;
};

// Symbol names of one patch set inside a module.
struct PatchSymbols {
    int version = 0;
    std::string patch;
    std::string lut;  // empty: the set has no lookup table
};

// The names used by the stock module on the target unit, for sets 1.02 and 2.05.
std::vector<PatchSymbols> defaultModulePatchSymbols();

// Patch provider that reads a set from a kernel module file, by symbol name.
class ModulePatchProvider : public PatchProvider {
public:
    // A patch or lookup table larger than this is refused.
    static constexpr size_t kMaxTableBytes = 64 * 1024;

    explicit ModulePatchProvider(std::string path,
                                 std::vector<PatchSymbols> symbols = defaultModulePatchSymbols())
        : path_(std::move(path)), symbols_(std::move(symbols)) {}
    bool load(int version, PatchSet& out, std::string& error) override;

private:
    std::string path_;
    std::vector<PatchSymbols> symbols_;
};

}  // namespace tef668x
