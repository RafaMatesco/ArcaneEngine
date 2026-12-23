#include "crash_log.h"
#include "raylib.h"

#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <deque>
#include <exception>
#include <mutex>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#define NOUSER
#include <windows.h>
#endif

namespace {

std::mutex g_logMutex;
std::deque<std::string> g_recentLogs;
constexpr size_t kMaxRecentLogs = 80;
FILE* g_logFile = nullptr;
std::string g_reportTitle = "ENGINE CRASH REPORT";

std::string CurrentTimestamp() {
    std::time_t now = std::time(nullptr);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &now);
#else
    localtime_r(&now, &tmBuf);
#endif
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmBuf);
    return buf;
}

void AppendLogLine(const char* level, const char* text) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    std::string line = "[" + CurrentTimestamp() + "] [" + level + "] " + (text ? text : "");
    g_recentLogs.push_back(line);
    if (g_recentLogs.size() > kMaxRecentLogs) {
        g_recentLogs.pop_front();
    }
    if (g_logFile) {
        std::fprintf(g_logFile, "%s\n", line.c_str());
        std::fflush(g_logFile);
    }
}

void WriteCrashReport(const char* title, const char* details) {
    FILE* f = std::fopen("crash.log", "w");
    if (!f) return;

    std::fprintf(f, "=== %s ===\n", g_reportTitle.c_str());
    std::fprintf(f, "Timestamp: %s\n", CurrentTimestamp().c_str());
    std::fprintf(f, "Error: %s\n", title ? title : "Unknown");
    if (details && details[0]) {
        std::fprintf(f, "Details: %s\n", details);
    }
    std::fprintf(f, "\n--- Recent Log History ---\n");
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        for (const auto& line : g_recentLogs) {
            std::fprintf(f, "%s\n", line.c_str());
        }
    }
    std::fflush(f);
    std::fclose(f);
}

void RaylibTraceCallback(int logLevel, const char* text, va_list args) {
    if (logLevel < LOG_INFO) return;

    char buf[512]{};
    std::vsnprintf(buf, sizeof(buf), text, args);

    const char* lvl = "INFO";
    if (logLevel == LOG_WARNING) lvl = "WARN";
    else if (logLevel == LOG_ERROR) lvl = "ERROR";
    else if (logLevel == LOG_FATAL) lvl = "FATAL";

    AppendLogLine(lvl, buf);
}

#ifdef _WIN32
LONG WINAPI UnhandledSehFilter(EXCEPTION_POINTERS* info) {
    unsigned long code = info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 0;
    void* addr = info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionAddress : nullptr;

    char details[256]{};
    std::snprintf(details, sizeof(details), "SEH ExceptionCode=0x%08lX Address=0x%p", code, addr);
    WriteCrashReport("Unhandled Windows SEH Exception", details);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

void TerminateHandler() {
    const char* msg = "Uncaught C++ exception or std::terminate()";
    try {
        auto ex = std::current_exception();
        if (ex) std::rethrow_exception(ex);
    } catch (const std::exception& e) {
        WriteCrashReport("Uncaught std::exception", e.what());
        std::abort();
    } catch (...) {
        WriteCrashReport("Uncaught unknown C++ exception", msg);
        std::abort();
    }
    WriteCrashReport("std::terminate called", msg);
    std::abort();
}

void SignalHandler(int sig) {
    char details[64]{};
    std::snprintf(details, sizeof(details), "Signal=%d", sig);
    WriteCrashReport("Fatal Signal", details);
    std::_Exit(1);
}

} // namespace

namespace engine::CrashLog {

void Init(const char* logFileName, const char* appReportTitle) {
    if (appReportTitle && appReportTitle[0]) {
        g_reportTitle = appReportTitle;
    }
    g_logFile = std::fopen(logFileName ? logFileName : "engine.log", "w");
    SetTraceLogCallback(RaylibTraceCallback);
    std::set_terminate(TerminateHandler);
    std::signal(SIGSEGV, SignalHandler);
    std::signal(SIGABRT, SignalHandler);
    std::signal(SIGFPE, SignalHandler);
#ifdef _WIN32
    SetUnhandledExceptionFilter(UnhandledSehFilter);
#endif
    Log("SYSTEM", "CrashLog inicializado.");
}

void Log(const char* category, const char* message) {
    AppendLogLine(category ? category : "ENGINE", message ? message : "");
}

void Shutdown() {
    Log("SYSTEM", "Encerramento limpo.");
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) {
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
}

} // namespace engine::CrashLog
