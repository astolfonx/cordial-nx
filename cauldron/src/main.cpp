#include "console.hpp"
#include "nro.hpp"
#include "runtime.hpp"
#include "window.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
    cauldron::Console console;
    std::string nro_path;
    bool headless = false;
    bool run_guest = false;
    bool trace_svc = false;
    uint64_t max_steps = 100000;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--headless") {
            headless = true;
        } else if (arg == "--run") {
            run_guest = true;
        } else if (arg == "--trace-svc") {
            trace_svc = true;
        } else if (arg == "--steps" && i + 1 < argc) {
            max_steps = std::stoull(argv[++i]);
        } else if (nro_path.empty()) {
            nro_path = arg;
        } else {
            console.error("unexpected argument: " + arg);
            return 2;
        }
    }

    if (nro_path.empty()) {
        std::cout << "cauldron 0.7.11\n";
        std::cout << "usage: cauldron <witchbrew.nro> [--headless] [--run] [--trace-svc] [--steps N]\n";
        return 2;
    }

    console.info("starting Witchbrew-only Switch runtime (cauldron v0.7.11: Unicorn AArch64 + appletOE domain stubs)");

    cauldron::NroImage nro;
    std::string err;
    if (!cauldron::load_nro(nro_path, nro, err)) {
        console.error(err);
        return 1;
    }
    cauldron::print_nro_info(nro);

    if (run_guest) {
        cauldron::Runtime runtime(console);
        runtime.set_trace_svc(trace_svc);
        if (!runtime.load(nro, err)) {
            console.error(err);
            return 1;
        }
        const cauldron::CpuRunResult res = runtime.run(max_steps);
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "execution stopped: steps=%llu pc=0x%llx fault=0x%llx opcode=0x%08x (%s)",
                      static_cast<unsigned long long>(res.steps),
                      static_cast<unsigned long long>(runtime.cpu().state().pc),
                      static_cast<unsigned long long>(res.fault_addr),
                      res.opcode,
                      res.message.c_str());
        if (res.reason == cauldron::CpuStopReason::Exited) {
            console.info(buf);
        } else {
            console.warn(buf);
            if (res.reason == cauldron::CpuStopReason::MemoryFault ||
                res.reason == cauldron::CpuStopReason::StepLimit) {
                const auto& st = runtime.cpu().state();
                char rbuf[384];
                std::snprintf(rbuf, sizeof(rbuf),
                              "regs: x0=0x%llx x1=0x%llx x2=0x%llx x3=0x%llx x19=0x%llx x20=0x%llx x21=0x%llx x22=0x%llx x23=0x%llx x24=0x%llx sp=0x%llx lr=0x%llx",
                              static_cast<unsigned long long>(st.x[0]),
                              static_cast<unsigned long long>(st.x[1]),
                              static_cast<unsigned long long>(st.x[2]),
                              static_cast<unsigned long long>(st.x[3]),
                              static_cast<unsigned long long>(st.x[19]),
                              static_cast<unsigned long long>(st.x[20]),
                              static_cast<unsigned long long>(st.x[21]),
                              static_cast<unsigned long long>(st.x[22]),
                              static_cast<unsigned long long>(st.x[23]),
                              static_cast<unsigned long long>(st.x[24]),
                              static_cast<unsigned long long>(st.sp),
                              static_cast<unsigned long long>(st.x[30]));
                console.warn(rbuf);
            }
        }
    }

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
