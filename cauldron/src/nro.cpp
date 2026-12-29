#include "nro.hpp"

#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace cauldron {

namespace {
uint32_t read_u32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
}  // namespace

bool load_nro(const std::string& path, NroImage& out, std::string& error) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        error = "cannot open NRO file: " + path;
        return false;
    }

    const std::streamsize file_size = in.tellg();
    if (file_size < 0x80) {
        error = "file is too small to be a valid NRO";
        return false;
    }

    out.bytes.resize(static_cast<size_t>(file_size));
    in.seekg(0, std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(out.bytes.data()), file_size)) {
        error = "failed to read NRO file";
        return false;
    }

    const uint8_t* base = out.bytes.data();
    // Standard NRO0 header starts at 0x10.
    if (std::memcmp(base + 0x10, "NRO0", 4) != 0) {
        error = "missing NRO0 magic at offset 0x10";
        return false;
    }

    out.mod_offset = read_u32(base + 0x04);
    out.size = read_u32(base + 0x18);
    if (out.size > out.bytes.size()) {
        error = "NRO header declares size larger than file";
        return false;
    }

    out.text = {read_u32(base + 0x20), read_u32(base + 0x24)};
    out.rodata = {read_u32(base + 0x28), read_u32(base + 0x2C)};
    out.data = {read_u32(base + 0x30), read_u32(base + 0x34)};
    out.bss_size = read_u32(base + 0x38);
    return true;
}

void print_nro_info(const NroImage& img) {
    std::cout << "[cauldron] NRO0 loaded: " << img.size << " bytes (file " << img.bytes.size() << " bytes)\n";
    auto show = [](const char* name, const NroSegment& s) {
        std::cout << "  " << std::left << std::setw(8) << name
                  << " off=0x" << std::hex << s.offset
                  << " size=0x" << s.size << std::dec
                  << " (" << (s.size / 1024) << " KiB)\n";
    };
    show(".text", img.text);
    show(".rodata", img.rodata);
    show(".data", img.data);
    std::cout << "  .bss     size=0x" << std::hex << img.bss_size << std::dec
              << " (" << (img.bss_size / 1024) << " KiB)\n";
    std::cout << "  mod0     off=0x" << std::hex << img.mod_offset << std::dec << "\n";
}

}  // namespace cauldron
