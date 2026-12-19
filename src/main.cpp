// Clifford the Big Red Dog: Learning Activities for macOS and Windows: runs the original Clifford.exe
// (ImaginEngine / Scholastic, 2001) in a purpose-built Win32 environment.
//
// Environment variables for testing:
//   CLF_DATA=<dir>      use this data folder instead of the per-user one
//   CLF_HEADLESS=1      no window or sound device
//   CLF_SCRIPT=<file>   scripted input: wait <ms> | move x y | click x y [right] | down/up x y |
//                       key <name|vk> | type <text> | shot <file.bmp> | log <msg> | quit
//   CLF_LOG=<file>      log file (default: clifford.log in the data folder); CLF_TRACE=1 logs every API call
//   CLF_SPEED=<x>       clock multiplier for headless runs
//   CLF_ARGS=<args>     extra command line for the game
#include <SDL.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "cpu.h"
#include "emu.h"
#include "host.h"
#include "importer.h"
#include "ui.h"
#include "vfs.h"

namespace fs = std::filesystem;

uint64_t g_exitDeadline = 0;  // set by MSVCRT exit()
namespace emu {
void setupProcess(const std::string& cmdLine);
void registerKernel32();
void registerAdvapi32();
void registerWinmm();
void registerWail();
extern bool g_inPeriodic;
extern char g_cdDrive;

static bool g_quit = false;
static int g_exitCode = 0;
std::function<void(uint32_t)> g_onClose;  // unset: the close button posts WM_CLOSE to the main window
bool quitRequested() { return g_quit; }
void requestQuit(int code) {
    g_quit = true;
    g_exitCode = code;
    if (cpu) cpu->halted = true;
}
int exitCode() { return g_exitCode; }
}  // namespace emu

namespace ui {
void registerMenuApi();
}

static const char* kTitle = "Clifford the Big Red Dog: Learning Activities";

static std::string dataDirectory() {
    if (const char* d = getenv("CLF_DATA")) return d;
    char* p = SDL_GetPrefPath("Scholastic", "Clifford Learning Activities");
    std::string s = p ? p : "./clifford-data/";
    SDL_free(p);
    while (!s.empty() && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    return s;
}

static void dumpState(cpu::CPU& c) {
    emu::log("CPU state: EIP=%08x EAX=%08x EBX=%08x ECX=%08x EDX=%08x ESI=%08x EDI=%08x EBP=%08x ESP=%08x FL=%08x",
             c.eip, c.r[cpu::EAX], c.r[cpu::EBX], c.r[cpu::ECX], c.r[cpu::EDX], c.r[cpu::ESI], c.r[cpu::EDI],
             c.r[cpu::EBP], c.r[cpu::ESP], c.flags);
    std::string st = "stack:";
    for (int i = 0; i < 16; i++) {
        char b[16];
        snprintf(b, sizeof b, " %08x", c.mem.rd(c.r[cpu::ESP] + 4 * i));
        st += b;
    }
    emu::log("%s", st.c_str());
}

int main(int argc, char** argv) {
    bool headless = getenv("CLF_HEADLESS") != nullptr;
    emu::g_trace = getenv("CLF_TRACE") != nullptr;
    if (!host::init(kTitle, headless)) {
        fprintf(stderr, "Could not start SDL: %s\n", SDL_GetError());
        return 1;
    }
    if (const char* s = getenv("CLF_SCRIPT")) host::loadScript(s);

    std::string data = dataDirectory();
    std::error_code ec;
    fs::create_directories(data, ec);
    if (argc >= 3 && std::string(argv[1]) == "--import") {  // command-line import (testing)
        std::string err;
        bool ok = importCD(argv[2], data, [](float f) { fprintf(stderr, "\rimporting %3d%%", (int)(f * 100)); }, err);
        fprintf(stderr, "\n%s\n", ok ? "imported" : err.c_str());
        host::shutdown();
        return ok ? 0 : 1;
    }
    if (argc >= 3 && std::string(argv[1]) == "--welcome-shot") {  // documentation/testing
        void welcomeShot(const std::string& path, const std::string& status);
        welcomeShot(argv[2], argc >= 4 ? argv[3] : "");
        host::shutdown();
        return 0;
    }
    if (!cdImported(data)) {
        if (headless || !runWelcome(data)) { host::shutdown(); return 0; }
    }
    prepareDrives(data);
    // A log in the data folder (replaced each launch), for diagnosing problems on other machines.
    if (const char* lf = getenv("CLF_LOG")) emu::setLogFile(lf);
    else emu::setLogFile(data + "/clifford.log");

    const std::string gameDir = kInstallDir;
    dos::g_vfs.drives['C'] = data + "/C";
    dos::g_vfs.drives['D'] = data + "/CD";
    emu::g_cdDrive = 'D';
    dos::g_vfs.curDrive = 'C';
    dos::g_vfs.curDir['C'] = gameDir.substr(2);
    dos::g_vfs.curDir['D'] = "";

    static cpu::Memory memory(emu::MEM_SIZE);
    static cpu::CPU proc(memory);
    emu::mem = &memory;
    emu::cpu = &proc;
    proc.log = [](const std::string& s) { emu::log("%s", s.c_str()); };

    emu::registerKernel32();
    emu::registerAdvapi32();
    emu::registerWinmm();
    emu::registerWail();
    emu::registerMsvcrt();
    emu::registerDdraw();
    ui::registerUser32();
    ui::registerGdi32();
    ui::registerComdlg32();
    emu::registerExtras();
    ui::fontInit();
    // the game's own fonts (the original setup installs them into Windows\Fonts)
    for (const char* f : {"SCHLBBWY.TTF", "SCHLMBWY.TTF"}) ui::fontAddFile(dos::g_vfs.toHost("C:\\WINDOWS\\FONTS\\" + std::string(f)));
    ui::gdiInitStock();
    ui::userInit();

    std::string err;
    const std::string exe = gameDir + "\\CLIFFORD.EXE";
    {
        // identify the game build (FNV-1a over the whole file)
        FILE* f = fopen(dos::g_vfs.toHost(exe).c_str(), "rb");
        uint32_t h = 2166136261u;
        long size = 0;
        if (f) {
            int ch;
            while ((ch = fgetc(f)) != EOF) { h = (h ^ (uint32_t)ch) * 16777619u; size++; }
            fclose(f);
        }
        emu::log("Clifford port %s; Clifford.exe %ld bytes, FNV-1a %08x", DH_VERSION, size, h);
    }
    emu::setDllSearchPath({gameDir, "C:\\WINDOWS\\SYSTEM", "C:\\WINDOWS"});
    if (!emu::loadPE(dos::g_vfs.toHost(exe), exe, err)) {
        host::errorBox(kTitle, "Could not load the game: " + err);
        host::shutdown();
        return 1;
    }
    std::string cmd = "\"" + exe + "\"";
    if (const char* a = getenv("CLF_ARGS")) cmd += std::string(" ") + a;
    emu::setupProcess(cmd);
    emu::runDllEntryPoints();
    if (!proc.fault.empty()) {
        emu::log("FAULT in DLL start-up: %s", proc.fault.c_str());
        dumpState(proc);
        host::errorBox(kTitle, "The game could not start.\n\n" + proc.fault);
        host::shutdown();
        return 1;
    }
    emu::setupProcess(cmd);  // the DLL entry points ran on the same stack; start the EXE fresh

    host::showCursor(false);

    // Mouse steering (the T-Bone maze): Clifford.exe's cursor manager polls GetCursorPos from 0x4911c6
    // with ESI = itself; its byte +0x97 is set while an activity steers by mouse movement, re-centring
    // the pointer with SetCursorPos whenever it gets within 40 px of the edge. While that is on, the real
    // pointer is kept inside the game picture (the game ran full screen, so it could never leave).
    static uint64_t lastSteerPoll = 0;
    static const uint8_t kPollSite[] = {0x8b, 0xf1, 0xe8};                 // 0x4911b7: mov esi, ecx; call
    static const uint8_t kPollCall[] = {0xff, 0x15, 0x24, 0xf3, 0x4f, 0x00};  // 0x4911c6: call [GetCursorPos]
    if (emu::mem->valid(0x4911b7, 3) && !memcmp(emu::mem->ptr(0x4911b7), kPollSite, 3) &&
        !memcmp(emu::mem->ptr(0x4911c6), kPollCall, 6)) {
        ui::g_getCursorPosHook = [](uint32_t ret) {
            if (ret != 0x4911cc) return;
            uint32_t self = emu::cpu->r[cpu::ESI];
            if (!emu::mem->valid(self + 0x97, 1)) return;
            bool steering = emu::mem->rb(self + 0x97) != 0;
            static bool was = false;
            if (steering != was) emu::log("mouse steering %s", steering ? "on" : "off");
            was = steering;
            lastSteerPoll = steering ? emu::nowMs() : 0;
            host::confineMouse(steering);
        };
    } else emu::log("mouse steering hook not enabled (unexpected code at 0x4911b7)");

    static bool stats = getenv("CLF_STATS") != nullptr;
    proc.periodic = [] {
        if (lastSteerPoll && emu::nowMs() - lastSteerPoll > 500) {  // the activity stopped polling
            lastSteerPoll = 0;
            host::confineMouse(false);
        }
        if (g_exitDeadline && emu::nowMs() > g_exitDeadline && !emu::quitRequested()) {
            emu::log("exit handlers did not finish (EIP %08x); quitting", emu::cpu->eip);
            emu::requestQuit(0);
            return;
        }
        // keep the window responsive while the game computes (AI turns); no guest callbacks here
        static uint64_t last = 0;
        uint64_t t = host::ticks();
        if (t - last >= 30) {
            last = t;
            // input is only queued here: handling it can call window procedures, which must not run
            // in the middle of a guest instruction
            emu::g_inPeriodic = true;
            ui::collectHostEvents();
            ui::present();
            emu::g_inPeriodic = false;
        }
        if (stats) {
            static uint64_t lastT = 0, lastI = 0;
            if (t - lastT >= 5000) {
                emu::log("stats: %.1f M instructions/s", (double)(emu::cpu->icount - lastI) / (double)(t - lastT) / 1000.0);
                lastT = t;
                lastI = emu::cpu->icount;
            }
        }
    };
    proc.run();

    int code = emu::exitCode();
    if (!proc.fault.empty() && !emu::quitRequested()) {
        emu::log("FAULT: %s", proc.fault.c_str());
        dumpState(proc);
        host::showCursor(true);
        host::errorBox(kTitle, "The game stopped unexpectedly.\n\n" + proc.fault + "\n\nDetails are in " + data + "/clifford.log");
        code = 1;
    }
    host::shutdown();
    return code;
}
