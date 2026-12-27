#include <switch.h>

#include "app.hpp"

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    // Initialize Switch system services needed by YotoSwitch
    socketInitializeDefault();
    nifmInitialize(NifmServiceType_User);
    plInitialize(PlServiceType_User);
    psmInitialize();

    {
        App app;
        if (app.init()) {
            app.run();
        }
        app.shutdown();
    }

    psmExit();
    plExit();
    nifmExit();
    socketExit();
    return 0;
}
