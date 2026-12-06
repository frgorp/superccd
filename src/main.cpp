#include "DngWriter.h"
#include "SuperCCDEngine.h"
#include "fltk/SuperCCDFltkApp.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#ifndef APP_VERSION_STRING
#define APP_VERSION_STRING "2.2.0"
#endif

static char error_log_path[4096] = "last_error.log";

static void initialize_error_log_path()
{
    namespace fs = std::filesystem;
    fs::path dir;
#if defined(_WIN32)
    if (const char *appdata = std::getenv("APPDATA"); appdata && *appdata) {
        dir = fs::path(appdata) / "SuperCCD2DNG";
    } else if (const char *profile = std::getenv("USERPROFILE"); profile && *profile) {
        dir = fs::path(profile) / ".superccd2dng";
    }
#else
    if (const char *xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
        dir = fs::path(xdg) / "SuperCCD2DNG";
    } else if (const char *home = std::getenv("HOME"); home && *home) {
        dir = fs::path(home) / ".local" / "share" / "SuperCCD2DNG";
    }
#endif
    if (!dir.empty()) {
        std::error_code ec;
        fs::create_directories(dir, ec);
        const std::string p = (dir / "last_error.log").string();
        std::snprintf(error_log_path, sizeof(error_log_path), "%s", p.c_str());
    }
}

static void write_log_message(const char *msg)
{
#if defined(_WIN32)
    HANDLE h = CreateFileA(error_log_path, FILE_APPEND_DATA, FILE_SHARE_WRITE | FILE_SHARE_READ,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        char buf[512];
        SYSTEMTIME st;
        GetLocalTime(&st);
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d - %s\r\n",
                      st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
        WriteFile(h, buf, static_cast<DWORD>(std::strlen(buf)), &written, nullptr);
        CloseHandle(h);
    }
#elif defined(__APPLE__) || defined(__unix__) || defined(__linux__)
    FILE *f = std::fopen(error_log_path, "a");
    if (f) {
        struct flock fl {};
        fl.l_type = F_WRLCK;
        fl.l_whence = SEEK_SET;
        fl.l_start = 0;
        fl.l_len = 0;
        if (fcntl(fileno(f), F_SETLK, &fl) == 0) {
            std::time_t t = std::time(nullptr);
            struct tm tm {};
            localtime_r(&t, &tm);
            char timestr[64];
            std::strftime(timestr, sizeof(timestr), "%Y-%m-%dT%H:%M:%S", &tm);
            std::fprintf(f, "%s - %s\n", timestr, msg);
            std::fflush(f);
            fl.l_type = F_UNLCK;
            fcntl(fileno(f), F_SETLK, &fl);
        }
        std::fclose(f);
    }
#else
    FILE *f = std::fopen(error_log_path, "a");
    if (f) {
        std::fprintf(f, "%s\n", msg);
        std::fclose(f);
    }
#endif
}

static void signal_handler(int signum)
{
    char msg[128];
    std::snprintf(msg, sizeof(msg), "Fatal signal %d", signum);
    write_log_message(msg);
    std::signal(signum, SIG_DFL);
    std::raise(signum);
}

static void my_terminate_handler()
{
    try {
        if (std::current_exception()) {
            std::rethrow_exception(std::current_exception());
        }
    } catch (const std::exception &ex) {
        write_log_message(ex.what());
    } catch (...) {
        write_log_message("Unknown terminate exception");
    }
    std::_Exit(1);
}

static void write_console_message(const char *message, bool isError = false)
{
    if (!message || !*message) {
        return;
    }
#if defined(_WIN32)
    const DWORD handleId = isError ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE;
    HANDLE output = GetStdHandle(handleId);
    bool attachedConsole = false;
    if (output == nullptr || output == INVALID_HANDLE_VALUE) {
        attachedConsole = AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;
        output = GetStdHandle(handleId);
    }
    if (output != nullptr && output != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(output, message, static_cast<DWORD>(std::strlen(message)), &written, nullptr);
    }
    if (attachedConsole) {
        FreeConsole();
    }
#else
    std::fputs(message, isError ? stderr : stdout);
#endif
}

static bool is_version_option(const char *argument)
{
    return std::strcmp(argument, "--version") == 0
        || std::strcmp(argument, "-v") == 0;
}

static bool is_help_option(const char *argument)
{
    return std::strcmp(argument, "--help") == 0
        || std::strcmp(argument, "-h") == 0;
}

static void print_version()
{
    char message[128];
    std::snprintf(message, sizeof(message), "SuperCCD2DNG version %s\n", APP_VERSION_STRING);
    write_console_message(message, false);
}

static void print_help()
{
    const char *help =
        "SuperCCD2DNG " APP_VERSION_STRING " — Fujifilm FinePix S3/S5 Pro Dual-Pixel S+R RAW Converter\n"
        "Usage:\n"
        "  superccd2dng [file.raf]                                    Launch GUI (optionally opening file.raf)\n"
        "  superccd2dng input.raf output.{dng|jpg|tif} [options]      CLI conversion\n"
        "Options:\n"
        "  --native-superccd        Lossless CFALayout=2 Native SuperCCD DNG (default for .dng)\n"
        "  --6mp                    6 MP square CFA DNG\n"
        "  --blend-formula=<name>   smooth|filmic|highlight|snr|easy|simple|type1|type2|linear\n"
        "  --auto-blend             Automatically choose the best S->R blend for the input frame\n"
        "  --start=<0..1>           Curve S->R transition start\n"
        "  --delay=<0.01..1>        Curve S->R transition width\n"
        "  --smoothness=<0..1>      Curve transition smoothness\n"
        "  --r-mix=<0..1>           Curve R-pixel highlight mix\n"
        "  --s7-mix=<0..1>          Classic blend mix (m)\n"
        "  --s7-gamma=<0.5..4>      Classic blend gamma (g)\n"
        "  --s7-power=<0.1..4>      Classic blend power (n)\n"
        "  --luma-nr=<0..1>         Luminance NR for JPG/TIFF export (default 0.5)\n"
        "  --chroma-nr=<0..1>       Chroma NR for JPG/TIFF export (default 0.5)\n"
        "  --r-luma-nr=<0..1>       R-pixel luminance NR\n"
        "  --max-width=<px>         Resize JPG/TIFF output to max width (0 = full 12.3 MP)\n"
        "  --jpeg-quality=<1..100>  JPEG quality (default 92)\n"
        "  --channel-mode=<m>       merged|s-only|r-only\n"
        "  --s-exposure=<-2..2>     S-channel exposure offset (EV)\n"
        "  --s-red-gain=<0.5..1.5>  S-channel red gain\n"
        "  --s-blue-gain=<0.5..1.5> S-channel blue gain\n"
        "  --r-exposure=<-2..2>     R-channel exposure offset (EV)\n"
        "  --r-red-gain=<0.5..1.5>  R-channel red gain\n"
        "  --r-blue-gain=<0.5..1.5> R-channel blue gain\n"
        "  --export-planes          Also export separate S and R plane DNGs\n"
        "  -v, --version            Print version\n"
        "  -h, --help               Print this help\n";
    write_console_message(help, false);
}

int main(int argc, char *argv[])
{
    std::set_terminate(my_terminate_handler);
    std::signal(SIGABRT, signal_handler);
    std::signal(SIGSEGV, signal_handler);
    std::signal(SIGFPE, signal_handler);
    std::signal(SIGILL, signal_handler);

    initialize_error_log_path();

    for (int i = 1; i < argc; ++i) {
        if (is_version_option(argv[i])) {
            print_version();
            return 0;
        }
        if (is_help_option(argv[i])) {
            print_help();
            return 0;
        }
    }

    // CLI conversion mode: superccd2dng <input.raf> <output.{dng|jpg|tif}> [options...]
    if (argc >= 3 && argv[1][0] != '-' && argv[2][0] != '-') {
        ConversionSettings settings;
        bool autoBlend = false;
        int maxWidth = 0;
        int jpegQuality = 92;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--auto-blend") == 0) {
                autoBlend = true;
            } else if (std::strcmp(argv[i], "--6mp") == 0 || std::strcmp(argv[i], "--6mp-cfa") == 0) {
                settings.exportMode = ExportMode::RawCfa6MP;
            } else if (std::strcmp(argv[i], "--native-superccd") == 0 ||
                       std::strcmp(argv[i], "--native-superccd-dng") == 0) {
                settings.exportMode = ExportMode::NativeSuperCcdDng;
            } else if (std::strcmp(argv[i], "--12mp-linear") == 0) {
                settings.exportMode = ExportMode::Linear12MPExperimental;
            } else if (std::strncmp(argv[i], "--linear-chroma=", 16) == 0) {
                settings.linearChromaSuppression = std::clamp(std::atof(argv[i] + 16), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--start=", 8) == 0) {
                settings.rTransitionStart = std::clamp(std::atof(argv[i] + 8), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--delay=", 8) == 0) {
                settings.rTransitionDelay = std::clamp(std::atof(argv[i] + 8), 0.01, 1.0);
            } else if (std::strncmp(argv[i], "--smoothness=", 13) == 0) {
                settings.rTransitionSmoothness = std::clamp(std::atof(argv[i] + 13), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--luma-nr=", 10) == 0) {
                settings.lumaNoiseReduction = std::clamp(std::atof(argv[i] + 10), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--chroma-nr=", 12) == 0) {
                settings.chromaNoiseReduction = std::clamp(std::atof(argv[i] + 12), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--r-luma-nr=", 12) == 0) {
                settings.rLumaNoiseReduction = std::clamp(std::atof(argv[i] + 12), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--max-width=", 12) == 0) {
                maxWidth = std::max(0, std::atoi(argv[i] + 12));
            } else if (std::strncmp(argv[i], "--jpeg-quality=", 15) == 0) {
                jpegQuality = std::clamp(std::atoi(argv[i] + 15), 1, 100);
            } else if (std::strncmp(argv[i], "--channel-mode=", 15) == 0) {
                const char *mode = argv[i] + 15;
                if (std::strcmp(mode, "s-only") == 0 || std::strcmp(mode, "s") == 0) {
                    settings.srChannelMode = superccd::SrChannelMode::SOnly;
                } else if (std::strcmp(mode, "r-only") == 0 || std::strcmp(mode, "r") == 0) {
                    settings.srChannelMode = superccd::SrChannelMode::ROnly;
                } else {
                    settings.srChannelMode = superccd::SrChannelMode::Merged;
                }
            } else if (std::strncmp(argv[i], "--r-mix=", 8) == 0) {
                settings.rMixStrength = std::clamp(std::atof(argv[i] + 8), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--blend-formula=", 16) == 0) {
                const char *f = argv[i] + 16;
                if (std::strcmp(f, "s7-simple") == 0 || std::strcmp(f, "simple") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::S7Simple;
                } else if (std::strcmp(f, "s7-type1") == 0 || std::strcmp(f, "type1") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::S7Type1;
                } else if (std::strcmp(f, "s7-type2") == 0 || std::strcmp(f, "type2") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::S7Type2;
                } else if (std::strcmp(f, "s7-easy") == 0 || std::strcmp(f, "easy") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::S7Easy;
                } else if (std::strcmp(f, "s7-linear") == 0 || std::strcmp(f, "linear") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::S7Linear;
                } else if (std::strcmp(f, "filmic") == 0 || std::strcmp(f, "filmic-soft-knee") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::FilmicSoftKnee;
                } else if (std::strcmp(f, "highlight") == 0 || std::strcmp(f, "highlight-priority") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::HighlightPriority;
                } else if (std::strcmp(f, "snr") == 0 || std::strcmp(f, "snr-optimal") == 0) {
                    settings.srBlendFormula = superccd::SrBlendFormula::SnrOptimal;
                } else {
                    settings.srBlendFormula = superccd::SrBlendFormula::SmoothCurve;
                }
            } else if (std::strncmp(argv[i], "--s7-mix=", 9) == 0) {
                settings.s7Mix = std::clamp(std::atof(argv[i] + 9), 0.0, 1.0);
            } else if (std::strncmp(argv[i], "--s7-gamma=", 11) == 0) {
                settings.s7Gamma = std::clamp(std::atof(argv[i] + 11), 0.5, 4.0);
            } else if (std::strncmp(argv[i], "--s7-power=", 11) == 0) {
                settings.s7Power = std::clamp(std::atof(argv[i] + 11), 0.1, 4.0);
            } else if (std::strncmp(argv[i], "--s-exposure=", 13) == 0) {
                settings.sExposureEv = std::clamp(std::atof(argv[i] + 13), -2.0, 2.0);
            } else if (std::strncmp(argv[i], "--s-red-gain=", 13) == 0) {
                settings.sRedGain = std::clamp(std::atof(argv[i] + 13), 0.5, 1.5);
            } else if (std::strncmp(argv[i], "--s-blue-gain=", 14) == 0) {
                settings.sBlueGain = std::clamp(std::atof(argv[i] + 14), 0.5, 1.5);
            } else if (std::strncmp(argv[i], "--r-exposure=", 13) == 0) {
                settings.rExposureEv = std::clamp(std::atof(argv[i] + 13), -2.0, 2.0);
            } else if (std::strncmp(argv[i], "--r-red-gain=", 13) == 0) {
                settings.rRedGain = std::clamp(std::atof(argv[i] + 13), 0.5, 1.5);
            } else if (std::strncmp(argv[i], "--r-blue-gain=", 14) == 0) {
                settings.rBlueGain = std::clamp(std::atof(argv[i] + 14), 0.5, 1.5);
            } else if (std::strcmp(argv[i], "--export-planes") == 0) {
                settings.exportPlaneImages = true;
            }
        }

        SuperCCDEngine engine;
        std::string error;
        if (autoBlend) {
            superccd::AutoBlendRecommendation rec;
            if (!engine.recommendAutoBlend(argv[1], rec, error)) {
                const std::string msg = "Auto-blend analysis failed: " + error + "\n";
                write_console_message(msg.c_str(), true);
                return 2;
            }
            settings.srBlendFormula = rec.formula;
            settings.rTransitionStart = rec.start;
            settings.rTransitionDelay = rec.width;
            settings.rTransitionSmoothness = rec.smoothness;
            settings.rMixStrength = rec.rMixStrength;
            const std::string info = rec.summary + "\n";
            write_console_message(info.c_str(), false);
        }
        std::string outExt = std::filesystem::path(argv[2]).extension().string();
        std::transform(outExt.begin(), outExt.end(), outExt.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool isJpg = (outExt == ".jpg" || outExt == ".jpeg");
        const bool isTif = (outExt == ".tif" || outExt == ".tiff");

        if (isJpg || isTif) {
            settings.previewMethod = PreviewMethod::AmazeDebayer;
            settings.previewRotation = SuperCCDEngine::readFileRotationDegrees(argv[1]);
            superccd::SceneImagePtr scene;
            if (!engine.renderScene(argv[1], settings, scene, error)) {
                const std::string msg = "Render failed: " + error + "\n";
                write_console_message(msg.c_str(), true);
                return 2;
            }
            superccd::EditParams edit;
            edit.reconstructHighlights = true;
            edit.reconstructThreshold = 92.0;
            edit.reconstructNeutralize = 60.0;

            bool ok = false;
            if (isJpg) {
                RgbImage8 img;
                if (maxWidth > 0 && maxWidth < scene->width) {
                    superccd::SceneRenderer renderer(*scene, edit);
                    const double aspect = static_cast<double>(scene->height) /
                                          static_cast<double>(std::max(scene->width, 1));
                    const int outH = std::max(1, static_cast<int>(std::lround(maxWidth * aspect)));
                    img = SuperCCDEngine::renderRegionRgb24(
                        renderer, 0.0, 0.0,
                        static_cast<double>(scene->width), static_cast<double>(scene->height),
                        maxWidth, outH);
                } else {
                    img = SuperCCDEngine::renderFullRgb24(*scene, edit);
                }
                ok = DngWriter::writeRgbJpeg(argv[2], img, jpegQuality, error);
            } else {
                const RgbImage16 img16 = SuperCCDEngine::renderFullRgb16(*scene, edit);
                const SuperCCDMetadata *meta = engine.hasCachedMetadata() ? &engine.cachedMetadata() : nullptr;
                ok = DngWriter::writeRgbTiff16(argv[2], img16, meta, error);
            }
            if (!ok) {
                const std::string msg = "Image export failed: " + error + "\n";
                write_console_message(msg.c_str(), true);
                return 2;
            }
            return 0;
        }

        if (!engine.process(argv[1], argv[2], settings, error)) {
            const std::string msg = "Conversion failed: " + error + "\n";
            write_console_message(msg.c_str(), true);
            return 2;
        }
        return 0;
    }

    std::string initialFile;
    if (argc == 2 && argv[1][0] != '-') {
        initialFile = argv[1];
    }
    return runSuperCcdFltkApp(argc, argv, initialFile);
}
