#pragma once

#include <string>

namespace cauldron {

// Terminal console backend for Witchbrew (stdout/stderr + svcOutputDebugString).
class Console {
public:
    void info(const std::string& msg) const;
    void warn(const std::string& msg) const;
    void error(const std::string& msg) const;
    void debug_string(const std::string& text) const;
};

}  // namespace cauldron
