#include "identity.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define ID_MIN 1000000000000000ull  // 16 digits, as the PC stand-in's
#define ID_SPAN 9000000000000000ull

static bool ReadIdentity(const char* path, EvrIdentity* out) {
    FILE* f = fopen(path, "r");
    if (!f) return false;
    uint64_t id = 0;
    char name[sizeof out->name] = "";
    char line[160];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "id=", 3)) {
            const char* v = line + 3;
            if (!strncmp(v, "OVR-ORG-", 8)) v += 8;
            if (*v < '0' || *v > '9') continue;  // strtoull would take a sign
            char* end;
            errno = 0;
            const unsigned long long n = strtoull(v, &end, 10);
            if (n != 0 && errno == 0 && *end == 0) id = n;
        } else if (!strncmp(line, "name=", 5)) {
            size_t k = 0;  // printable ASCII only, as Echo shows it
            for (const char* p = line + 5; *p && k < sizeof name - 1; p++)
                if (*p >= 0x20 && *p < 0x7f) name[k++] = *p;
            name[k] = 0;
        }
    }
    fclose(f);
    if (id == 0) return false;
    out->id = id;
    if (name[0]) snprintf(out->name, sizeof out->name, "%s", name);
    else snprintf(out->name, sizeof out->name, "EchoVR-%04u", (unsigned)(id % 10000));
    return true;
}

static void MakeDirs(const char* dir) {
    char p[256];
    snprintf(p, sizeof p, "%s", dir);
    for (char* s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0770);
            *s = '/';
        }
    mkdir(p, 0770);
}

// Written to a temporary file first: a start killed half way never leaves half an id behind.
static bool SaveIdentity(const char* dir, const EvrIdentity* who) {
    char path[320], tmp[330];
    snprintf(path, sizeof path, "%s/ovr_user_generated.txt", dir);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    MakeDirs(dir);
    FILE* f = fopen(tmp, "w");
    if (!f) return false;
    const bool wrote = fprintf(f, "id=%llu\nname=%s\n", (unsigned long long)who->id, who->name) > 0 && fflush(f) == 0 &&
                       fsync(fileno(f)) == 0;
    if (fclose(f) != 0 || !wrote || rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static uint64_t RandomId(void) {
    uint64_t v = 0;
    const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    const bool ok = fd >= 0 && read(fd, &v, sizeof v) == (ssize_t)sizeof v;
    if (fd >= 0) close(fd);
    if (!ok) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        v = ((uint64_t)t.tv_sec * 1000000007ull) ^ ((uint64_t)t.tv_nsec << 20) ^ (uint64_t)getpid();
    }
    return ID_MIN + v % ID_SPAN;
}

void EvrIdentityResolve(const char* sharedDir, const char* ownDir, EvrIdentity* out) {
    char overridePath[320], shared[320], own[320];
    snprintf(overridePath, sizeof overridePath, "%s/ovr_user.txt", sharedDir);
    snprintf(shared, sizeof shared, "%s/ovr_user_generated.txt", sharedDir);
    snprintf(own, sizeof own, "%s/ovr_user_generated.txt", ownDir);
    memset(out, 0, sizeof *out);

    EvrIdentity made;
    memset(&made, 0, sizeof made);
    const bool inShared = ReadIdentity(shared, &made);
    const bool inOwn = !inShared && ReadIdentity(own, &made);
    if (!inShared && !inOwn) {
        if (ReadIdentity(overridePath, out)) {  // an override needs no generated id
            out->source = kEvrIdOverride;
            return;
        }
        made.id = RandomId();
        snprintf(made.name, sizeof made.name, "EchoVR-%04u", (unsigned)(made.id % 10000));
    }
    made.source = inShared ? kEvrIdShared : inOwn ? kEvrIdOwn : kEvrIdNew;
    // The two copies are kept the same; the shared one wins (the installer may have put it back).
    EvrIdentity copy;
    made.savedShared = inShared || SaveIdentity(sharedDir, &made);
    made.savedOwn = (ReadIdentity(own, &copy) && copy.id == made.id) || SaveIdentity(ownDir, &made);
    if (ReadIdentity(overridePath, out)) {
        out->source = kEvrIdOverride;
        out->savedShared = made.savedShared;
        out->savedOwn = made.savedOwn;
        return;
    }
    *out = made;
}

const char* EvrIdentitySourceName(EvrIdentitySource s) {
    switch (s) {
        case kEvrIdOverride: return "from the player's ovr_user.txt";
        case kEvrIdShared: return "from an earlier start";
        case kEvrIdOwn: return "from an earlier start (app folder)";
        case kEvrIdNew: return "made now";
    }
    return "?";
}
