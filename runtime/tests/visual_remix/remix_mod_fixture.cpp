// The one runtime service vb_remix_mod.cpp asks for besides the mod runtime:
// whether this process is in a network match. The test switches it.
#include "netplay.h"

int g_test_netplay = 0;

extern "C" int vb_netplay_enabled(void) { return g_test_netplay; }
