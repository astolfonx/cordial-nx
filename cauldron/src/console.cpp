#include "console.hpp"

#include <iostream>

namespace cauldron {

void Console::info(const std::string& msg) const {
    std::cout << "[cauldron] " << msg << std::endl;
}

void Console::warn(const std::string& msg) const {
    std::cout << "[cauldron][warn] " << msg << std::endl;
}

void Console::error(const std::string& msg) const {
    std::cerr << "[cauldron][error] " << msg << std::endl;
}

void Console::debug_string(const std::string& text) const {
    std::cout << "[guest] " << text << std::endl;
}

}  // namespace cauldron
