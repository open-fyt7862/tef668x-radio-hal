// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

#include "tef668x/elf_patch.h"

using namespace tef668x;

namespace {

// Builds a small synthetic relocatable ELF64 file with one data section, an
// optional relocation section and a NOBITS section. Contents are made up.
struct ElfBuilder {
    struct Sym {
        std::string name;
        uint64_t value;
        uint64_t size;
        uint16_t shndx;
        uint8_t type;
    };
    std::vector<uint8_t> rodata;
    std::vector<Sym> syms;
    std::vector<uint64_t> relocs;  // offsets into .rodata
    uint16_t elfType = 1;
    uint8_t elfClass = 2;

    static constexpr uint16_t kRodata = 1, kBss = 5;

    static void put16(std::vector<uint8_t>& b, size_t o, uint16_t v) {
        b[o] = v & 0xff;
        b[o + 1] = v >> 8;
    }
    static void put32(std::vector<uint8_t>& b, size_t o, uint32_t v) {
        for (int i = 0; i < 4; ++i) b[o + i] = (v >> (8 * i)) & 0xff;
    }
    static void put64(std::vector<uint8_t>& b, size_t o, uint64_t v) {
        for (int i = 0; i < 8; ++i) b[o + i] = (v >> (8 * i)) & 0xff;
    }

    std::vector<uint8_t> build() const {
        std::vector<uint8_t> strtab{0};
        std::vector<uint32_t> nameOff;
        for (const auto& s : syms) {
            nameOff.push_back(static_cast<uint32_t>(strtab.size()));
            strtab.insert(strtab.end(), s.name.begin(), s.name.end());
            strtab.push_back(0);
        }
        std::vector<uint8_t> out(64, 0);
        auto append = [&out](const std::vector<uint8_t>& v) {
            size_t at = out.size();
            out.insert(out.end(), v.begin(), v.end());
            return at;
        };
        const size_t rodataOff = append(rodata);
        const size_t strOff = append(strtab);
        std::vector<uint8_t> symtab(24 * (syms.size() + 1), 0);
        for (size_t i = 0; i < syms.size(); ++i) {
            const size_t o = 24 * (i + 1);
            put32(symtab, o, nameOff[i]);
            symtab[o + 4] = syms[i].type;
            put16(symtab, o + 6, syms[i].shndx);
            put64(symtab, o + 8, syms[i].value);
            put64(symtab, o + 16, syms[i].size);
        }
        const size_t symOff = append(symtab);
        std::vector<uint8_t> rela(24 * relocs.size(), 0);
        for (size_t i = 0; i < relocs.size(); ++i) put64(rela, 24 * i, relocs[i]);
        const size_t relaOff = append(rela);
        const size_t shoff = out.size();
        out.resize(shoff + 6 * 64, 0);
        auto sh = [&](int i, uint32_t type, uint64_t off, uint64_t size, uint32_t link, uint32_t info,
                      uint64_t entsize) {
            const size_t o = shoff + 64 * i;
            put32(out, o + 4, type);
            put64(out, o + 24, off);
            put64(out, o + 32, size);
            put32(out, o + 40, link);
            put32(out, o + 44, info);
            put64(out, o + 56, entsize);
        };
        sh(1, 1, rodataOff, rodata.size(), 0, 0, 0);
        sh(2, 2, symOff, symtab.size(), 3, 1, 24);
        sh(3, 3, strOff, strtab.size(), 0, 0, 0);
        sh(4, 4, relaOff, rela.size(), 2, kRodata, 24);
        sh(5, 8, 0, 4096, 0, 0, 0);
        out[0] = 0x7f;
        out[1] = 'E';
        out[2] = 'L';
        out[3] = 'F';
        out[4] = elfClass;
        out[5] = 1;
        out[6] = 1;
        put16(out, 16, elfType);
        put16(out, 18, 183);
        put64(out, 40, shoff);
        put16(out, 52, 64);
        put16(out, 58, 64);
        put16(out, 60, 6);
        return out;
    }
};

std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i);
    return v;
}

ElfBuilder twoSets() {
    ElfBuilder b;
    b.rodata = pattern(400, 1);
    b.syms = {
        {"PatchByteValues", 0, 100, ElfBuilder::kRodata, 1},
        {"LutByteValues", 100, 20, ElfBuilder::kRodata, 1},
        {"PatchByteValues205", 200, 90, ElfBuilder::kRodata, 1},
        {"LutByteValues205", 300, 30, ElfBuilder::kRodata, 1},
    };
    return b;
}

std::string writeTemp(const std::vector<uint8_t>& bytes) {
    const char* base = std::getenv("TMPDIR");
    std::string tmpl = std::string(base && *base ? base : "/tmp") + "/tef668x-elf-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    int fd = ::mkstemp(buf.data());
    if (fd < 0) return {};
    ::close(fd);
    std::ofstream o(buf.data(), std::ios::binary);
    o.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return buf.data();
}

std::vector<uint8_t> slice(const std::vector<uint8_t>& v, size_t at, size_t n) {
    return std::vector<uint8_t>(v.begin() + static_cast<std::ptrdiff_t>(at),
                                v.begin() + static_cast<std::ptrdiff_t>(at + n));
}

}  // namespace

TEST(ElfImage, ReadsSymbolBytes) {
    ElfBuilder b = twoSets();
    ElfImage elf;
    std::string e;
    ASSERT_TRUE(elf.parse(b.build(), e)) << e;
    std::vector<uint8_t> out;
    ASSERT_TRUE(elf.symbol("LutByteValues", 1024, out, e)) << e;
    EXPECT_EQ(out, slice(b.rodata, 100, 20));
    EXPECT_TRUE(elf.hasSymbol("PatchByteValues205"));
    EXPECT_FALSE(elf.hasSymbol("Nope"));
}

TEST(ElfImage, RejectsNonElfAndWrongClassAndType) {
    ElfImage elf;
    std::string e;
    EXPECT_FALSE(elf.parse(std::vector<uint8_t>(100, 0), e));
    ElfBuilder b = twoSets();
    b.elfClass = 1;
    EXPECT_FALSE(elf.parse(b.build(), e));
    b = twoSets();
    b.elfType = 3;  // shared object
    EXPECT_FALSE(elf.parse(b.build(), e));
    EXPECT_NE(e.find("relocatable"), std::string::npos);
}

TEST(ElfImage, RejectsTruncatedFile) {
    auto bytes = twoSets().build();
    bytes.resize(bytes.size() - 10);  // cuts the section header table
    ElfImage elf;
    std::string e;
    EXPECT_FALSE(elf.parse(bytes, e));
}

TEST(ElfImage, RejectsSectionOutsideFile) {
    ElfBuilder b = twoSets();
    auto bytes = b.build();
    const size_t shoff = bytes.size() - 6 * 64;
    ElfBuilder::put64(bytes, shoff + 64 + 32, 1u << 30);  // .rodata size
    ElfImage elf;
    std::string e;
    EXPECT_FALSE(elf.parse(bytes, e));
}

TEST(ElfImage, RefusesBadSymbols) {
    ElfBuilder b = twoSets();
    b.syms.push_back({"Dup", 0, 4, ElfBuilder::kRodata, 1});
    b.syms.push_back({"Dup", 8, 4, ElfBuilder::kRodata, 1});
    b.syms.push_back({"Undef", 0, 4, 0, 1});
    b.syms.push_back({"Func", 0, 4, ElfBuilder::kRodata, 2});
    b.syms.push_back({"Past", 390, 20, ElfBuilder::kRodata, 1});
    b.syms.push_back({"Huge", 0, ~uint64_t{0}, ElfBuilder::kRodata, 1});
    b.syms.push_back({"Bss", 0, 16, ElfBuilder::kBss, 1});
    b.syms.push_back({"Empty", 0, 0, ElfBuilder::kRodata, 1});
    b.syms.push_back({"Abs", 0, 4, 0xfff1, 1});
    ElfImage elf;
    std::string e;
    ASSERT_TRUE(elf.parse(b.build(), e)) << e;
    std::vector<uint8_t> out;
    for (const char* name : {"Dup", "Undef", "Func", "Past", "Bss", "Empty", "Abs", "Missing"}) {
        EXPECT_FALSE(elf.symbol(name, 1024, out, e)) << name;
    }
    EXPECT_FALSE(elf.symbol("Huge", ~size_t{0}, out, e));
    EXPECT_FALSE(elf.symbol("PatchByteValues", 99, out, e));  // over the caller's limit
    EXPECT_NE(e.find("limit"), std::string::npos);
}

TEST(ElfImage, RefusesSymbolOverlappingRelocation) {
    ElfBuilder b = twoSets();
    b.relocs = {96};  // 8-byte relocation at 96..103 reaches into LutByteValues (100..119)
    ElfImage elf;
    std::string e;
    ASSERT_TRUE(elf.parse(b.build(), e)) << e;
    std::vector<uint8_t> out;
    EXPECT_FALSE(elf.symbol("LutByteValues", 1024, out, e));
    EXPECT_NE(e.find("relocation"), std::string::npos);
    EXPECT_FALSE(elf.symbol("PatchByteValues", 1024, out, e));  // 0..99 also contains 96
    EXPECT_TRUE(elf.symbol("PatchByteValues205", 1024, out, e)) << e;
}

TEST(ModulePatch, LoadsBothVersions) {
    ElfBuilder b = twoSets();
    const std::string path = writeTemp(b.build());
    ASSERT_FALSE(path.empty());
    ModulePatchProvider p(path);
    PatchSet s;
    std::string e;
    ASSERT_TRUE(p.load(102, s, e)) << e;
    EXPECT_EQ(s.version, 102);
    EXPECT_EQ(s.patch, slice(b.rodata, 0, 100));
    EXPECT_EQ(s.lut, slice(b.rodata, 100, 20));
    ASSERT_TRUE(p.load(205, s, e)) << e;
    EXPECT_EQ(s.patch, slice(b.rodata, 200, 90));
    EXPECT_EQ(s.lut, slice(b.rodata, 300, 30));
    EXPECT_FALSE(p.load(101, s, e));
    std::remove(path.c_str());
}

TEST(ModulePatch, MissingFileAndMissingLut) {
    PatchSet s;
    std::string e;
    ModulePatchProvider missing("/nonexistent/tef668x/module.ko");
    EXPECT_FALSE(missing.load(102, s, e));

    ElfBuilder b = twoSets();
    b.syms.pop_back();  // no LutByteValues205
    const std::string path = writeTemp(b.build());
    ModulePatchProvider p(path);
    EXPECT_FALSE(p.load(205, s, e));
    EXPECT_NE(e.find("LutByteValues205"), std::string::npos);
    // A custom map can declare a set without a lookup table.
    ModulePatchProvider noLut(path, {{205, "PatchByteValues205", ""}});
    ASSERT_TRUE(noLut.load(205, s, e)) << e;
    EXPECT_TRUE(s.lut.empty());
    std::remove(path.c_str());
}

// Optional check against the stock module, which is never part of this
// repository. Set TEF668X_TEST_MODULE to its path to run it. Only sizes and
// success are checked; no bytes are printed.
TEST(ModulePatch, StockModuleIfProvided) {
    const char* path = std::getenv("TEF668X_TEST_MODULE");
    if (!path || !*path) GTEST_SKIP() << "TEF668X_TEST_MODULE not set";
    ModulePatchProvider p(path);
    for (int version : {102, 205}) {
        PatchSet s;
        std::string e;
        ASSERT_TRUE(p.load(version, s, e)) << e;
        EXPECT_GT(s.patch.size(), 1000u) << version;
        EXPECT_FALSE(s.lut.empty()) << version;
    }
}
