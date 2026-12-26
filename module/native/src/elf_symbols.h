#pragma once

#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstring>
#include <map>
#include <string>
#include <string_view>

// Read only the loaded ART image's .dynsym/.symtab, including prefix lookups.
// No scanning/mapping of unrelated libraries or writes to ART data structures.
class ElfSymbols {
public:
    ElfSymbols() = default;
    ElfSymbols(const ElfSymbols&) = delete;
    ElfSymbols& operator=(const ElfSymbols&) = delete;
    ~ElfSymbols() {
        if (image_ != MAP_FAILED) munmap(image_, size_);
    }

    bool load(const char* path, uintptr_t bias) {
        if (image_ != MAP_FAILED) return false;
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        struct stat info {};
        if (fstat(fd, &info) || info.st_size < static_cast<off_t>(sizeof(ElfW(Ehdr)))) {
            close(fd);
            return false;
        }
        size_ = static_cast<size_t>(info.st_size);
        image_ = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (image_ == MAP_FAILED) return false;
        const auto* header = static_cast<const ElfW(Ehdr)*>(image_);
        if (memcmp(header->e_ident, ELFMAG, SELFMAG) ||
            header->e_ident[EI_CLASS] != (sizeof(void*) == 8 ? ELFCLASS64 : ELFCLASS32) ||
            header->e_ident[EI_DATA] != ELFDATA2LSB || header->e_shentsize != sizeof(ElfW(Shdr)) ||
            !bounds(header->e_shoff, size_t(header->e_shnum) * sizeof(ElfW(Shdr))))
            return false;
        auto* sections = reinterpret_cast<const ElfW(Shdr)*>(bytes() + header->e_shoff);
        for (size_t i = 0; i < header->e_shnum; ++i) {
            const auto& section = sections[i];
            if ((section.sh_type != SHT_DYNSYM && section.sh_type != SHT_SYMTAB) ||
                section.sh_entsize != sizeof(ElfW(Sym)) || section.sh_link >= header->e_shnum ||
                !bounds(section.sh_offset, section.sh_size))
                continue;
            const auto& strings = sections[section.sh_link];
            if (strings.sh_type != SHT_STRTAB || !bounds(strings.sh_offset, strings.sh_size)) continue;
            const char* names = reinterpret_cast<const char*>(bytes() + strings.sh_offset);
            auto* symbols = reinterpret_cast<const ElfW(Sym)*>(bytes() + section.sh_offset);
            for (size_t j = 0; j < section.sh_size / sizeof(ElfW(Sym)); ++j) {
                const auto& symbol = symbols[j];
                if (!symbol.st_value || symbol.st_shndx == SHN_UNDEF || symbol.st_name >= strings.sh_size) continue;
                const char* name = names + symbol.st_name;
                if (!memchr(name, '\0', strings.sh_size - symbol.st_name)) continue;
                symbols_.emplace(name, reinterpret_cast<void*>(bias + symbol.st_value));
            }
        }
        return !symbols_.empty();
    }

    void* find(std::string_view name, bool prefix = false) const {
        auto item = symbols_.lower_bound(std::string(name));
        if (item == symbols_.end()) return nullptr;
        std::string_view found(item->first);
        return (found == name || (prefix && found.substr(0, name.size()) == name)) ? item->second : nullptr;
    }

private:
    bool bounds(size_t offset, size_t count) const { return offset <= size_ && count <= size_ - offset; }
    const unsigned char* bytes() const { return static_cast<const unsigned char*>(image_); }
    void* image_ = MAP_FAILED;
    size_t size_ = 0;
    std::map<std::string, void*> symbols_;
};
