// What vb_remix_mod.cpp asks for besides the mod runtime: whether this process
// is in a network match, which the test switches, and the depth replay, which
// has a test of its own (remix_depth_test.cpp).
#include "netplay.h"
#include "vb_remix.h"

int g_test_netplay = 0;

extern "C" int vb_netplay_enabled(void) { return g_test_netplay; }

void vb_remix::stop_depth() {}
