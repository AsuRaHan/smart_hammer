#include "Core/Application.h"

#include <spdlog/spdlog.h>

int main()
{
    // [%t] — id потока, сразу видно, что пишет сетевой поток, а что главный.
    spdlog::set_pattern("[%H:%M:%S.%e] [%^%l%$] [t:%t] %v");

    spdlog::info("SHam starting...");

    Core::Application app;
    if (!app.Init()) {
        spdlog::critical("Failed to initialize");
        return 1;
    }
    return app.Run();
}