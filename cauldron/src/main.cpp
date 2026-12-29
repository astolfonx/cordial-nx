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
    uint64_t fb_addr = 0x18000000ULL;  // default Switch main-display framebuffer address
    uint64_t chunk_steps = 2000;        // instructions per graphics refresh
    int fb_w = 1280;
    int fb_h = 720;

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
        } else if (arg == "--fb-addr" && i + 1 < argc) {
            fb_addr = std::stoull(argv[++i], nullptr, 16);
        } else if (arg == "--fb-w" && i + 1 < argc) {
            fb_w = std::stoi(argv[++i]);
        } else if (arg == "--fb-h" && i + 1 < argc) {
            fb_h = std::stoi(argv[++i]);
        } else if (arg == "--chunk" && i + 1 < argc) {
            chunk_steps = std::stoull(argv[++i]);
        } else if (nro_path.empty()) {
            nro_path = arg;
        } else {
            console.error("unexpected argument: " + arg);
            return 2;
        }
    }

    if (nro_path.empty()) {
        std::cout << "cauldron 0.8.0\n";
        std::cout << "usage: cauldron <witchbrew.nro> [--headless] [--run] [--trace-svc]\n";
        std::cout << "       [--steps N] [--fb-addr ADDR] [--fb-w W] [--fb-h H] [--chunk N]\n";
        return 2;
    }

    console.info("starting Witchbrew-only Switch runtime (cauldron v0.8.0: AArch64 decoder + CRC32/FP/NEON + guest framebuffer)");

    cauldron::NroImage nro;
    std::string err;
    if (!cauldron::load_nro(nro_path, nro, err)) {
        console.error(err);
        return 1;
    }
    cauldron::print_nro_info(nro);

    // Open the graphics window before running the guest so the user sees
    // live framebuffer updates instead of a static post-execution color.
    cauldron::Window* win = nullptr;
    if (!headless) {
        win = new cauldron::Window(fb_w, fb_h);
        if (!win->open("Cauldron — Witchbrew", err)) {
            console.warn(err);
            console.info("continuing in terminal-only mode");
            delete win;
            win = nullptr;
        } else {
            console.info("graphics window opened (" + std::to_string(fb_w) + "x" +
                         std::to_string(fb_h) + "); framebuffer at 0x" +
                         [&]() { char b[24]; std::snprintf(b, sizeof(b), "%llx",
                                 static_cast<unsigned long long>(fb_addr)); return std::string(b); }() +
                         "; press Esc to quit");
        }
    }

    std::vector<uint32_t> frame(static_cast<size_t>(fb_w) * fb_h, 0xFF1E1428u);
    uint64_t total_steps = 0;
    cauldron::CpuStopReason stop_reason = cauldron::CpuStopReason::Ok;
    std::string stop_msg;
    uint32_t stop_opcode = 0;

    if (run_guest) {
        cauldron::Runtime runtime(console);
        runtime.set_trace_svc(trace_svc);
        if (!runtime.load(nro, err)) {
            console.error(err);
            delete win;
            return 1;
        }

        // Run the guest in chunks, refreshing the framebuffer after each chunk.
        // This lets the user watch the guest execute instead of waiting for
        // the full run to finish before seeing any output.
        bool quit = false;
        while (total_steps < max_steps && !quit) {
            const uint64_t remaining = max_steps - total_steps;
            const uint64_t this_chunk = (chunk_steps < remaining) ? chunk_steps : remaining;
            const cauldron::CpuRunResult res = runtime.run(this_chunk);
            total_steps += res.steps;

            if (res.reason == cauldron::CpuStopReason::Exited) {
                stop_reason = res.reason;
                stop_msg = res.message;
                stop_opcode = res.opcode;
                break;
            }
            if (res.reason == cauldron::CpuStopReason::UnimplementedInstruction ||
                res.reason == cauldron::CpuStopReason::MemoryFault) {
                stop_reason = res.reason;
                stop_msg = res.message;
                stop_opcode = res.opcode;
                break;
            }
            // StepLimit means the chunk completed normally — keep going
            // until the overall max_steps is reached.
            if (total_steps >= max_steps) {
                stop_reason = cauldron::CpuStopReason::StepLimit;
                stop_msg = "reached step limit";
                stop_opcode = res.opcode;
                break;
            }

            // Refresh the framebuffer from guest memory.
            if (win) {
                bool have_fb = false;
                if (fb_addr != 0 && runtime.memory().read(fb_addr, frame.data(),
                        static_cast<size_t>(fb_w) * fb_h * 4)) {
                    have_fb = true;
                }
                if (!have_fb) {
                    // No framebuffer at the configured address — show a
                    // running indicator with the step count instead.
                    for (size_t i = 0; i < frame.size(); ++i) {
                        frame[i] = 0xFF1A1A2E;
                    }
                    // Draw a simple "running" bar
                    const size_t bar_w = static_cast<size_t>(fb_w) / 4;
                    const size_t bar_h = 8;
                    const size_t bar_x = (static_cast<size_t>(fb_w) - bar_w) / 2;
                    const size_t bar_y = fb_h / 2;
                    const double pct = static_cast<double>(total_steps) /
                                       static_cast<double>(max_steps);
                    for (int y = 0; y < static_cast<int>(bar_h); ++y) {
                        for (int x = 0; x < static_cast<int>(bar_w); ++x) {
                            const size_t idx = static_cast<size_t>(bar_y + y) * fb_w +
                                               (bar_x + x);
                            if (static_cast<double>(x) / bar_w < pct) {
                                frame[idx] = 0xFF4A90D9u;
                            }
                        }
                    }
                }
                win->present(frame.data(), fb_w);
                if (win->poll_quit()) {
                    quit = true;
                    console.info("quit requested by user");
                    break;
                }
            }
        }

        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "execution stopped: steps=%llu pc=0x%llx fault=0x%llx opcode=0x%08x (%s)",
                      static_cast<unsigned long long>(total_steps),
                      static_cast<unsigned long long>(runtime.cpu().state().pc),
                      static_cast<unsigned long long>(stop_reason == cauldron::CpuStopReason::Ok ? 0 : runtime.cpu().state().pc),
                      stop_opcode,
                      stop_msg.c_str());
        if (stop_reason == cauldron::CpuStopReason::Exited) {
            console.info(buf);
        } else {
            console.warn(buf);
            if (stop_reason == cauldron::CpuStopReason::MemoryFault ||
                stop_reason == cauldron::CpuStopReason::UnimplementedInstruction ||
                stop_reason == cauldron::CpuStopReason::StepLimit) {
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

    // Keep the window open after the guest stops so the user can view the
    // final framebuffer state.
    if (win) {
        console.info("guest execution finished; window stays open (press Esc to quit)");
        while (!win->poll_quit()) {
            win->present(frame.data(), fb_w);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        delete win;
    } else if (headless) {
        console.info("headless mode: graphics window disabled");
    }

    return 0;
}
