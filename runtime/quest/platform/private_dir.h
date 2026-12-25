/* Where this app may write and load code from: /data/data/<package> for the headset's first account. A second account's apps
 * live in /data/user/<number>/<package>, and /data/data/<package> is closed to them ("Permission denied"): up to 1.0.2
 * the runtime could not be put there, and such a player got plain Echo. C and C++. */
#pragma once

#include <stdio.h>
#include <unistd.h>

/* Android's uid = account number * 100000 + the app's own number. */
static inline unsigned EvrAccountOf(unsigned uid) { return uid / 100000u; }

static inline void EvrPrivateDirFor(char* out, size_t cap, const char* package, unsigned uid) {
    const unsigned account = EvrAccountOf(uid);
    if (account == 0)
        snprintf(out, cap, "/data/data/%s", package);
    else
        snprintf(out, cap, "/data/user/%u/%s", account, package);
}

static inline void EvrPrivateDir(char* out, size_t cap, const char* package) {
    EvrPrivateDirFor(out, cap, package, (unsigned)getuid());
}
