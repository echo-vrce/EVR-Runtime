// Who this headset is to the community server: "OVR-ORG-<id>" (the login's accountid) and a display name.
//
// Order (the same as the PC stand-in's, less Meta's own platform, which this library replaces):
//   1. <shared>/ovr_user.txt            the player's own override: "id=<decimal>" (or "id=OVR-ORG-<decimal>"), "name=..."
//   2. <shared>/ovr_user_generated.txt  the id made on first start
//   3. <own>/ovr_user_generated.txt     its copy in the app's private folder
//   4. a new random 16-digit id, written to both places
// A file whose id cannot be read counts as absent. Android removes the shared folder when the app is uninstalled; the
// installer app keeps the generated file across a reinstall. A lost id only means linking the headset once more.
// Nothing here depends on who signed the APK.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { kEvrIdOverride, kEvrIdShared, kEvrIdOwn, kEvrIdNew } EvrIdentitySource;

typedef struct {
    uint64_t id;
    char name[64];
    EvrIdentitySource source;
    bool savedShared, savedOwn;  // the generated file is there now
} EvrIdentity;

void EvrIdentityResolve(const char* sharedDir, const char* ownDir, EvrIdentity* out);
const char* EvrIdentitySourceName(EvrIdentitySource s);

#ifdef __cplusplus
}
#endif
