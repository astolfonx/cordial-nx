#include "console.hpp"
#include "nro.hpp"
#include "window.hpp"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
    cauldron::Console console;
    std::string nro_path;
    bool headless = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--headless") {
            headless = true;
        } else if (nro_path.empty()) {
            nro_path = arg;
        } else {
            console.error("unexpected argument: " + arg);
            return 2;
        }
    }

    if (nro_path.empty()) {
        std::cout << "usage: cauldron <witchbrew.nro> [--headless]\n";
        return 2;
    }

    console.info("starting Witchbrew-only Switch runtime (cauldron)");

    cauldron::NroImage nro;
    std::string err;
    if (!cauldron::load_nro(nro_path, nro, err)) {
        console.error(err);
        return 1;
    }
    cauldron::print_nro_info(nro);

    if (headless) {
        console.info("headless mode: graphics window disabled");
        return 0;
    }

    cauldron::Window win(1280, 720);
    if (!win.open("Cauldron — Witchbrew", err)) {
        console.warn(err);
        console.info("continuing in terminal-only mode");
        return 0;
    }

    console.info("graphics window opened (1280x720); press Esc or close window to exit");
    std::vector<uint32_t> frame(1280 * 720, 0xFF1E1428u);
    while (!win.poll_quit()) {
        win.present(frame.data(), 1280);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    return 0;
}
