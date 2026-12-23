#pragma once

namespace engine::CrashLog {
    // Inicializa captura de exceções fatais (SEH/terminate/sinais) e callback de log do backend gráfico.
    void Init(const char* logFileName = "engine.log", const char* appReportTitle = "ENGINE CRASH REPORT");
    void Log(const char* category, const char* message);
    void Shutdown();
}
