#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cauldron {

// Separate graphics window (1280x720 RGBA8888 framebuffer).
// Uses SDL2 when built with CAULDRON_HAS_SDL2=1.
class Window {
public:
    Window(int width = 1280, int height = 720);
    ~Window();

    bool open(const std::string& title, std::string& error);
    void present(const uint32_t* rgba, int pitch_pixels);
    bool poll_quit();
    void close();

    int width() const { return width_; }
    int height() const { return height_; }
    bool is_open() const { return open_; }

private:
    int width_;
    int height_;
    bool open_ = false;
    void* sdl_window_ = nullptr;
    void* sdl_renderer_ = nullptr;
    void* sdl_texture_ = nullptr;
};

}  // namespace cauldron
