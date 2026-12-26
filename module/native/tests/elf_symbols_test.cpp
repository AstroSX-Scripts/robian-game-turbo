#include "engine/art/elf_symbols.h"
#include <cassert>
#include <cstdio>

int main(int argc, char** argv) {
    assert(argc == 2);
    ElfSymbols valid;
    assert(valid.load(argv[1], 0x100000));
    auto entry = valid.find("zygisk_module_entry");
    assert(entry && reinterpret_cast<uintptr_t>(entry) > 0x100000);
    assert(valid.find("zygisk_module_", true) == entry);
    assert(!valid.find("not_an_actual_symbol"));
    assert(!valid.find("zygisk_module_entry_suffix", true));
    ElfSymbols missing;
    assert(!missing.load("/a/nonexistent/elf-image", 0));
    assert(!missing.find("anything"));
    char path[] = "output/elf-truncated-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    ElfW(Ehdr) header{};
    memcpy(header.e_ident, ELFMAG, SELFMAG);
    header.e_ident[EI_CLASS] = ELFCLASS64;
    header.e_ident[EI_DATA] = ELFDATA2LSB;
    header.e_shentsize = sizeof(ElfW(Shdr));
    header.e_shnum = 1;
    header.e_shoff = 0xffffffff;  // outside the image: must be rejected
    assert(write(fd, &header, sizeof(header)) == sizeof(header));
    close(fd);
    ElfSymbols truncated;
    assert(!truncated.load(path, 0));
    assert(!truncated.find("anything"));
    unlink(path);
    puts("PASS: exact/prefix ELF lookup and missing/truncated image rejection");
}
