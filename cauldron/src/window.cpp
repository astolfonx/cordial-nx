#include "window.hpp"

#ifdef CAULDRON_HAS_SDL2
#include <SDL.h>
#endif

namespace cauldron {

Window::Window(int width, int height) : width_(width), height_(height) {}

Window::~Window() { close(); }

bool Window::open(const std::string& title, std::string& error) {
#ifdef CAULDRON_HAS_SDL2
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        error = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    auto* win = SDL_CreateWindow(
        title.c_str(),
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        width_,
        height_,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!win) {
        error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        SDL_Quit();
        return false;
    }
    auto* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) {
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!ren) {
        error = std::string("SDL_CreateRenderer failed: ") + SDL_GetError();
        SDL_DestroyWindow(win);
        SDL_Quit();
        return false;
    }
    auto* tex = SDL_CreateTexture(
        ren,
        SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STREAMING,
        width_,
        height_);
    if (!tex) {
        error = std::string("SDL_CreateTexture failed: ") + SDL_GetError();
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return false;
    }
    sdl_window_ = win;
    sdl_renderer_ = ren;
    sdl_texture_ = tex;
    open_ = true;
    return true;
#else
    (void)title;
    error = "built without SDL2 (reconfigure with SDL2 installed for the graphics window)";
    return false;
#endif
}

void Window::present(const uint32_t* rgba, int pitch_pixels) {
#ifdef CAULDRON_HAS_SDL2
    if (!open_ || !rgba) return;
    auto* ren = static_cast<SDL_Renderer*>(sdl_renderer_);
    auto* tex = static_cast<SDL_Texture*>(sdl_texture_);
    SDL_UpdateTexture(tex, nullptr, rgba, pitch_pixels * 4);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, nullptr, nullptr);
    SDL_RenderPresent(ren);
#else
    (void)rgba;
    (void)pitch_pixels;
#endif
}

bool Window::poll_quit() {
#ifdef CAULDRON_HAS_SDL2
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) return true;
        if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) return true;
    }
#endif
    return false;
}

void Window::close() {
#ifdef CAULDRON_HAS_SDL2
    if (sdl_texture_) {
        SDL_DestroyTexture(static_cast<SDL_Texture*>(sdl_texture_));
        sdl_texture_ = nullptr;
    }
    if (sdl_renderer_) {
        SDL_DestroyRenderer(static_cast<SDL_Renderer*>(sdl_renderer_));
        sdl_renderer_ = nullptr;
    }
    if (sdl_window_) {
        SDL_DestroyWindow(static_cast<SDL_Window*>(sdl_window_));
        sdl_window_ = nullptr;
    }
    if (open_) {
        SDL_Quit();
        open_ = false;
    }
#endif
}

}  // namespace cauldron
