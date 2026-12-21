// login/ovr_diag.h: observe-only instrumentation of pnsovr's RadPlugin init, to study the OVR provider's standup.
// Enabled by plugins\config.json "ovr_diag": true; off by default.
//
// It hooks CNSProvider::LoadByName and pnsovr's RadPluginSetAllocator / RadPluginInit / RadPluginMain / InitGlobals,
// logging the call order, the thread id of each, and (right before InitGlobals' faulting deref) the memory-context
// TLS index + its per-thread value + the global memory context. It changes no behaviour except one safety net: if the
// per-thread memory context InitGlobals is about to dereference is null (the known crash), it logs that and returns
// without calling InitGlobals, so the run does not hard-fault at that site. Everything is prologue-guarded and
// SEH-wrapped: a different build, or any fault, is logged, never crashed-on.
#pragma once

namespace evr_ovrdiag {

// With standup=false it is observe-only. With standup=true ("ovr_standup") it also drives pnsovr's RadPlugin setup
// (RadPluginSetAllocator + RadPluginInit) before InitGlobals, to create the memory context the engine never sets up.
// Returns whether the LoadByName hook was installed.
bool Install(bool standup);

}  // namespace evr_ovrdiag
