#include "Core/Application.h"

int main()
{
    Core::Application app;

    if (!app.Init())
        return 1;

    return app.Run();
}