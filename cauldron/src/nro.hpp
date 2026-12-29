#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cauldron {

struct NroSegment {
    uint32_t offset = 0;
    uint32_t size = 0;
};

struct NroImage {
    uint32_t mod_offset = 0;
    uint32_t size = 0;
    NroSegment text{};
    NroSegment rodata{};
    NroSegment data{};
    uint32_t bss_size = 0;
    std::vector<uint8_t> bytes;
};

// Loads and validates a Nintendo Switch NRO0 image from disk.
bool load_nro(const std::string& path, NroImage& out, std::string& error);

// Prints a summary of the parsed NRO segments to stdout.
void print_nro_info(const NroImage& img);

}  // namespace cauldron
