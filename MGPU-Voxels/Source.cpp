#include "Windows.h"
#include "d3dApp.h"
#include "SampleApp.h"
#include <sstream>

using namespace Common;

int WINAPI WinMain(const HINSTANCE hInstance, HINSTANCE prevInstance,
                   PSTR cmdLine, int showCmd)
{
    // Enable run-time memory check for debug builds.
#if defined(DEBUG) | defined(_DEBUG)
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif

    try
    {
        VoxelOptions options;
        std::istringstream args(cmdLine);
        for (std::string arg; args >> arg;) {
            if (arg == "--benchmark") options.benchmarkRadius = 1;
            else if (arg == "--benchmark-large") options.benchmarkRadius = 3;
            else if (arg == "--gpu") options.gpu = true;
            else if (arg == "--culling") options.mode = MeshingMode::Culling;
        }
        SampleApp theApp(hInstance, options);
        if (!theApp.Initialize())
            return 0;

        return theApp.Run();
    }
    catch (DxException& e)
    {
        MessageBox(nullptr, e.ToString().c_str(), L"HR Failed", MB_OK);
        return 0;
    }
}
