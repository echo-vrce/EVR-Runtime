// OVR platform stand-in wiring (PC): let the real OVR provider (pnsovr) sign in without a live Meta session.
//
// Echo VR is delisted, so Meta's LibOVRPlatform reports the viewer as not entitled and returns no logged-in user;
// pnsovr then refuses login with "One or more prerequisites are missing". pnsovr also validates that the
// LibOVRPlatform it loads comes from the Oculus runtime path, so the platform DLL cannot just be replaced on disk.
//
// Instead EVR-Runtime ships its own evr_ovrplatform.dll (runtime/ovrplatform/) and, the moment pnsovr is mapped,
// rewrites pnsovr's import table for LibOVRPlatform64_1.dll so every platform call lands in that stand-in: it reports
// entitled and supplies a logged-in user, org-scoped id, username and proof, so pnsovr sends its login and Echo signs
// in to the community server with its own config. Meta's loader still binds and initialises, so pnsovr's own init
// check passes. No pnsovr code is required, though the entitlement verdict is also pinned as a belt-and-braces guard.
//
// Install() registers an OS loader notification (LdrRegisterDllNotification) so the redirect is in place before
// pnsovr's RadPluginMain runs; it is a no-op that logs and leaves pnsovr untouched if the stand-in cannot be loaded.
#pragma once

namespace evr_platform {

// Arm the pnsovr import redirect (and entitlement pin). Returns true if the loader notification was registered.
bool Install();

}  // namespace evr_platform
