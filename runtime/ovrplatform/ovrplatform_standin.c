// LibOVRPlatform64_1.dll stand-in (PC) -- a local replacement for Meta's Oculus Platform SDK loader.
//
// Echo VR was delisted, so Meta's real LibOVRPlatform64_1.dll (loaded from the Oculus runtime) reports the viewer as
// NOT entitled and returns no logged-in user. pnsovr.dll (the game's OVR net-service provider) then fails its login
// with "Log in request failed: One or more prerequisites are missing", because the org-scoped id, Oculus username and
// user proof never resolve.
//
// This DLL exports the same Oculus Platform C functions pnsovr uses and answers them locally, with no Meta session:
//   platform init                  success
//   entitlement check              a reply that is not an error (so the provider does not exit)
//   logged-in user / org id /      this stand-in's user; the user proof and access token are present, so pnsovr sends
//   username / proof / token       its login and Echo signs in to the community server with its own config
//   friends / rooms / invites /    empty lists, or a non-transient "not available" error the game logs and ignores
//   purchases / rich presence
//   microphone / VoIP / packets    handles that produce no data (voice is not carried by this stand-in yet)
// Replies arrive through ovr_PopMessage on the next poll, exactly as they would from Meta's loader.
//
// pnsovr validates that the LibOVRPlatform it loads comes from the Oculus runtime path, so this cannot simply replace
// that file. Instead it is built as its own DLL (evr_ovrplatform.dll) and loaded by EVR-Runtime, which then redirects
// pnsovr's import table for LibOVRPlatform64_1.dll to the exports here (see ovr_platform_pc.cpp). Meta's real loader
// still binds and initialises so pnsovr's init check passes, but every platform call pnsovr makes afterwards lands in
// this stand-in. No pnsovr code is patched.
//
// This is our own implementation; it ports the shape of the EchoQuestXR (EchoFrame) Steam Frame stand-in to Win32.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601  // Windows 7+: GetTickCount64
#endif
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXPORT __declspec(dllexport)

typedef uint64_t ovrRequest;
typedef uint64_t ovrID;

// ---------------------------------------------------------------------------
// logging (to LibOVRPlatform_standin.log next to this DLL) and identity
// ---------------------------------------------------------------------------
static CRITICAL_SECTION g_lock;
static char g_dir[MAX_PATH];        // this DLL's directory, with trailing backslash
static char g_logPath[MAX_PATH];

static void Log(const char* fmt, ...) {
  FILE* f = fopen(g_logPath, "a");
  if (!f) return;
  SYSTEMTIME t;
  GetLocalTime(&t);
  fprintf(f, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list ap;
  va_start(ap, fmt);
  vfprintf(f, fmt, ap);
  va_end(ap);
  fputc('\n', f);
  fclose(f);
}
// log the first call of a named function (for the generated stubs and once-only notices)
#define ONCE(name) do { static int seen_; if (!seen_) { seen_ = 1; Log("%s (stand-in)", name); } } while (0)

// ---------------------------------------------------------------------------
// identity: the user id(s) and name this stand-in reports, resolved once, in this order:
//   1. "ovr_user.txt" (beside this DLL, or in the game's plugins folder): an explicit override.
//      "id=<decimal>" or "id=OVR-ORG-<decimal>", and "name=<display name>", one per line.
//   2. Meta's real platform: pnsovr loads Meta's LibOVRPlatform64_1.dll from the Oculus runtime and initialises it
//      (synchronously) just before it asks for the logged-in user, so we ask it for the real app-scoped id, the real
//      org-scoped id (the OVR-ORG number) and the Oculus username. Nothing else pops Meta's message queue now (pnsovr
//      pops ours), so we pump it here until both replies arrive or a short timeout passes.
//   3. a generated identity, made once per player: a random 16-digit id and a random "EchoVR-XXXXXXXX" name (system
//      cryptographic generator), saved to %LOCALAPPDATA%\EVR-Runtime\ovr_identity.txt -- per Windows user and outside
//      the game folder, so it survives reinstalls and updates and a shared game folder never duplicates a player.
// Resolution runs on the first id query (never from DllMain: it may call into Meta's DLL and write a file).
// ---------------------------------------------------------------------------
static const ovrID kUserID = 0x4563686f56525231ull;  // "EchoVRR1": only until resolution has run
static HMODULE g_self;
static CRITICAL_SECTION g_idLock;
static volatile LONG g_resolved;
static int g_override;                // identity came from ovr_user.txt
static ovrID g_appId = kUserID;       // ovr_GetLoggedInUserID / ovr_User_GetID
static ovrID g_orgId = kUserID;       // ovr_OrgScopedID_GetID: the OVR-ORG number
static char g_userName[64] = "EchoVR";
static char g_nonce[33];
static int g_initialized;

static uint64_t g_empty[32];  // every opaque object Echo reads points here; the accessors below answer with no data
static uint64_t g_error[4];
static const char kNotAvailable[] = "Meta's Platform SDK is not available (EchoVR LibOVRPlatform stand-in)";

static void CopyName(char* out, size_t n, const char* in) {
  size_t k = 0;
  for (const char* p = in; p && *p && k < n - 1; ++p)
    if (*p >= 0x20 && *p < 0x7f) out[k++] = *p;
  if (k) out[k] = 0;
}

// Read "id=" / "name=" lines. Returns whether a valid non-zero id was found; name is set only when present.
static int ReadUserFile(const char* path, ovrID* id, char* name, size_t n) {
  FILE* f = fopen(path, "r");
  if (!f) return 0;
  int found = 0;
  char line[160];
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    if (!strncmp(line, "id=", 3)) {
      const char* v = line + 3;
      if (!strncmp(v, "OVR-ORG-", 8)) v += 8;
      char* end;
      unsigned long long x = strtoull(v, &end, 10);
      if (x && end != v && !*end) { *id = x; found = 1; }
    } else if (!strncmp(line, "name=", 5)) {
      CopyName(name, n, line + 5);
    }
  }
  fclose(f);
  return found;
}

// The game's plugins folder (<exe dir>\plugins\), else this DLL's folder.
static void PluginsDir(char* out, size_t n) {
  char exe[MAX_PATH] = {0};
  if (GetModuleFileNameA(NULL, exe, MAX_PATH)) {
    char* slash = strrchr(exe, '\\');
    if (slash) {
      slash[1] = 0;
      snprintf(out, n, "%splugins\\", exe);
      DWORD a = GetFileAttributesA(out);
      if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) return;
    }
  }
  snprintf(out, n, "%s", g_dir);
}

// DllMain: only the explicit override file is read here.
static void LoadIdentity(void) {
  char dirs[2][MAX_PATH];
  snprintf(dirs[0], MAX_PATH, "%s", g_dir);
  PluginsDir(dirs[1], MAX_PATH);
  for (int i = 0; i < 2; ++i) {
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%sovr_user.txt", dirs[i]);
    ovrID id = 0;
    if (ReadUserFile(path, &id, g_userName, sizeof g_userName)) {
      g_appId = g_orgId = id;
      g_override = 1;
      Log("user %llu \"%s\" from %s (override)", (unsigned long long)id, g_userName, path);
      return;
    }
  }
}

// Cryptographic random bytes (RtlGenRandom, advapi32's SystemFunction036). Falls back to a timer-seeded mix only if
// the system generator is somehow unavailable. Never called from DllMain (it may load advapi32).
typedef BOOLEAN(WINAPI* RtlGenRandomFn)(PVOID, ULONG);
static void RandomBytes(void* out, ULONG n) {
  static RtlGenRandomFn gen;
  if (!gen) {
    HMODULE adv = LoadLibraryA("advapi32.dll");
    if (adv) gen = (RtlGenRandomFn)(void*)GetProcAddress(adv, "SystemFunction036");
  }
  if (gen && gen(out, n)) return;
  LARGE_INTEGER qpc;
  QueryPerformanceCounter(&qpc);
  uint64_t x = (uint64_t)qpc.QuadPart ^ GetTickCount64() ^ ((uint64_t)GetCurrentProcessId() << 32) ^
               (uint64_t)(uintptr_t)out;
  for (ULONG k = 0; k < n; ++k) {
    x += 0x9E3779B97F4A7C15ull;
    uint64_t z = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    ((uint8_t*)out)[k] = (uint8_t)(z ^ (z >> 31));
  }
  Log("warning: system random generator unavailable; used a timer-seeded fallback");
}

// A fresh identity: a 16-digit id (like Meta's) and "EchoVR-" + 8 characters from a 32-letter alphabet without
// look-alikes (0/O, 1/I): 32^8 = ~1.1e12 names and 9e15 ids, both drawn from the system's cryptographic generator,
// so two players drawing the same name or id is practically impossible.
static void NewIdentity(ovrID* id, char* name, size_t n) {
  static const char kAlphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
  uint64_t r;
  RandomBytes(&r, sizeof r);
  *id = 1000000000000000ull + r % 9000000000000000ull;
  uint8_t b[8];
  RandomBytes(b, sizeof b);
  char made[16] = "EchoVR-";
  for (int k = 0; k < 8; ++k) made[7 + k] = kAlphabet[b[k] & 31];
  made[15] = 0;
  CopyName(name, n, made);
}

// The old short generated name ("EchoVR-" + 4 digits): only 10,000 of them, so it is replaced on migration.
static int IsShortGeneratedName(const char* s) {
  if (strncmp(s, "EchoVR-", 7) != 0) return 0;
  for (int k = 7; k < 11; ++k)
    if (s[k] < '0' || s[k] > '9') return 0;
  return s[11] == 0;
}

// Where this player's identity lives: %LOCALAPPDATA%\EVR-Runtime\ovr_identity.txt. Per Windows user and outside the
// game folder, so it survives reinstalls and runtime updates, and a copied or shared game folder never carries it to
// another player. Falls back to the game's plugins folder only if LOCALAPPDATA is unavailable.
static int IdentityPath(char* out, size_t n) {
  char base[MAX_PATH];
  DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof base);
  if (len == 0 || len >= sizeof base) return 0;
  char dir[MAX_PATH];
  snprintf(dir, sizeof dir, "%s\\EVR-Runtime", base);
  CreateDirectoryA(dir, NULL);
  DWORD a = GetFileAttributesA(dir);
  if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return 0;
  snprintf(out, n, "%s\\ovr_identity.txt", dir);
  return 1;
}

// Write id/name to path through a temporary file, so a crash mid-write never leaves a half identity.
static int SaveIdentity(const char* path, ovrID id, const char* name) {
  char tmp[MAX_PATH + 8];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE* f = fopen(tmp, "w");
  if (!f) return 0;
  int ok = fprintf(f, "id=%llu\nname=%s\n", (unsigned long long)id, name) > 0;
  ok = (fclose(f) == 0) && ok;
  if (ok) ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
  if (!ok) DeleteFileA(tmp);
  return ok;
}

// This player's saved generated identity, created on first use. A game-folder file from older builds
// (plugins\ovr_user_generated.txt) is moved over once, keeping its id (so a community server that already linked
// that id still knows the player) but replacing a short name, and then deleted from the game folder.
static void GeneratedIdentity(ovrID* id, char* name, size_t n) {
  char path[MAX_PATH], plugins[MAX_PATH], legacy[MAX_PATH];
  PluginsDir(plugins, sizeof plugins);
  snprintf(legacy, sizeof legacy, "%sovr_user_generated.txt", plugins);
  const int perUser = IdentityPath(path, sizeof path);
  if (!perUser) snprintf(path, sizeof path, "%s", legacy);

  char saved[64] = "";
  if (ReadUserFile(path, id, saved, sizeof saved) && saved[0] && !IsShortGeneratedName(saved)) {
    CopyName(name, n, saved);
    Log("generated user %llu \"%s\" from %s", (unsigned long long)*id, saved, path);
    return;
  }
  ovrID newId = 0;
  char newName[64] = "";
  NewIdentity(&newId, newName, sizeof newName);

  ovrID keep = 0;
  char legacyName[64] = "";
  const char* how = "new";
  if (*id) {  // our own file, but with an old short name (or none): keep the id, new name
    keep = *id;
    how = "renamed";
  } else if (perUser && ReadUserFile(legacy, &keep, legacyName, sizeof legacyName)) {
    how = "moved from the game folder";
  } else {
    keep = 0;
  }
  *id = keep ? keep : newId;
  CopyName(name, n, newName);
  const int saveOk = SaveIdentity(path, *id, name);
  if (saveOk && perUser && strcmp(how, "moved from the game folder") == 0) DeleteFileA(legacy);
  Log("generated user %llu \"%s\" (%s; %s %s)", (unsigned long long)*id, name, how,
      saveOk ? "saved to" : "COULD NOT SAVE", path);
}

// Meta's Platform SDK, as pnsovr loaded it (never this stand-in).
typedef bool (*RealIsInitFn)(void);
typedef ovrID (*RealGetIdFn)(void);
typedef ovrRequest (*RealReqIdFn)(ovrID);
typedef ovrRequest (*RealReqFn)(void);
typedef void* (*RealPopFn)(void);
typedef void (*RealFreeFn)(void*);
typedef ovrRequest (*RealMsgReqFn)(void*);
typedef bool (*RealMsgBoolFn)(void*);
typedef void* (*RealMsgPtrFn)(void*);
typedef ovrID (*RealHandleIdFn)(void*);
typedef const char* (*RealHandleStrFn)(void*);

// Fills *app, *org and name from Meta's platform where it can; leaves the rest untouched.
static void QueryRealIdentity(ovrID* app, ovrID* org, char* name, size_t n) {
  HMODULE real = GetModuleHandleA("LibOVRPlatform64_1.dll");
  if (!real || real == g_self) {
    Log("real id: Meta's LibOVRPlatform64_1.dll is not loaded");
    return;
  }
#define REAL(T, var, sym) T var = (T)(void*)GetProcAddress(real, sym)
  REAL(RealIsInitFn, isInit, "ovr_IsPlatformInitialized");
  REAL(RealGetIdFn, getId, "ovr_GetLoggedInUserID");
  REAL(RealReqIdFn, reqOrg, "ovr_User_GetOrgScopedID");
  REAL(RealReqFn, reqUser, "ovr_User_GetLoggedInUser");
  REAL(RealPopFn, pop, "ovr_PopMessage");
  REAL(RealFreeFn, freeMsg, "ovr_FreeMessage");
  REAL(RealMsgReqFn, reqIdOf, "ovr_Message_GetRequestID");
  REAL(RealMsgBoolFn, isError, "ovr_Message_IsError");
  REAL(RealMsgPtrFn, getErr, "ovr_Message_GetError");
  REAL(RealHandleStrFn, errText, "ovr_Error_GetMessage");
  REAL(RealMsgPtrFn, msgOrg, "ovr_Message_GetOrgScopedID");
  REAL(RealHandleIdFn, orgIdOf, "ovr_OrgScopedID_GetID");
  REAL(RealMsgPtrFn, msgUser, "ovr_Message_GetUser");
  REAL(RealHandleStrFn, oculusId, "ovr_User_GetOculusID");
#undef REAL
  if (!getId || !reqOrg || !reqUser || !pop || !freeMsg || !reqIdOf || !isError || !msgOrg || !orgIdOf || !msgUser ||
      !oculusId) {
    Log("real id: Meta's platform is missing an export; not used");
    return;
  }
  if (isInit && !isInit()) {
    Log("real id: Meta's platform is not initialised");
    return;
  }
  ovrID id = getId();
  if (!id) {
    Log("real id: Meta's platform reports no logged-in user");
    return;
  }
  *app = id;
  Log("real id: app-scoped %llu", (unsigned long long)id);

  ovrRequest wantOrg = reqOrg(id), wantUser = reqUser();
  int needOrg = wantOrg != 0, needUser = wantUser != 0;
  const ULONGLONG deadline = GetTickCount64() + 3000;
  while ((needOrg || needUser) && GetTickCount64() < deadline) {
    void* m = pop();
    if (!m) { Sleep(10); continue; }
    ovrRequest rid = reqIdOf(m);
    const bool err = isError(m);
    const char* why = err && getErr && errText ? errText(getErr(m)) : NULL;
    if (needOrg && rid == wantOrg) {
      needOrg = 0;
      void* h = err ? NULL : msgOrg(m);
      ovrID o = h ? orgIdOf(h) : 0;
      if (o) { *org = o; Log("real id: org-scoped %llu", (unsigned long long)o); }
      else Log("real id: org-scoped id request failed: %s", why ? why : "no id");
    } else if (needUser && rid == wantUser) {
      needUser = 0;
      void* h = err ? NULL : msgUser(m);
      const char* s = h ? oculusId(h) : NULL;
      if (s && *s) { CopyName(name, n, s); Log("real id: Oculus name \"%s\"", name); }
      else Log("real id: logged-in user request failed: %s", why ? why : "no name");
    }
    freeMsg(m);
  }
  if (needOrg || needUser) Log("real id: Meta's platform did not answer in time");
}

static void ResolveIdentity(void) {
  if (g_resolved) return;
  EnterCriticalSection(&g_idLock);
  if (!g_resolved) {
    if (!g_override) {
      ovrID app = 0, org = 0;
      char name[64] = "";
      QueryRealIdentity(&app, &org, name, sizeof name);
      if (!org || !app || !name[0]) {
        ovrID gen = 0;
        char genName[64] = "EchoVR";
        GeneratedIdentity(&gen, genName, sizeof genName);
        if (!org) org = gen;
        if (!app) app = gen;
        if (!name[0]) CopyName(name, sizeof name, genName);
      }
      g_appId = app;
      g_orgId = org;
      CopyName(g_userName, sizeof g_userName, name);
      Log("identity: OVR-ORG-%llu, app-scoped %llu, \"%s\"", (unsigned long long)g_orgId,
          (unsigned long long)g_appId, g_userName);
    }
    InterlockedExchange(&g_resolved, 1);
  }
  LeaveCriticalSection(&g_idLock);
}

static ovrID UserID(void) { ResolveIdentity(); return g_appId; }
static ovrID OrgID(void) { ResolveIdentity(); return g_orgId; }
static const char* UserName(void) { ResolveIdentity(); return g_userName; }

// ---------------------------------------------------------------------------
// message queue: a request returns an id and queues a reply; ovr_PopMessage drains it
// ---------------------------------------------------------------------------
typedef struct Message {
  struct Message* next;
  uint32_t type;
  ovrRequest id;
  bool error;
  const char* text;
} Message;

static Message* g_head;
static Message* g_tail;
static ovrRequest g_nextId = 1;

static ovrRequest Reply(uint32_t type, bool error, const char* text) {
  Message* m = (Message*)calloc(1, sizeof(Message));
  EnterCriticalSection(&g_lock);
  ovrRequest id = g_nextId++;
  if (m) {
    m->type = type;
    m->id = id;
    m->error = error;
    m->text = text;
    if (g_tail) g_tail->next = m; else g_head = m;
    g_tail = m;
  }
  LeaveCriticalSection(&g_lock);
  return id;
}

// ovrMessage_Entitlement_GetIsViewerEntitled: the one reply type pnsovr's Update checks (movz/movk 0x186b58b1).
#define MESSAGE_ENTITLEMENT 0x186B58B1u

// ---------------------------------------------------------------------------
// platform init (pnsovr resolves these by name and calls one of them)
// ---------------------------------------------------------------------------
// Ready the queue identity before any request. Called from DllMain, because pnsovr's own init resolves and calls
// Meta's LibOVRPlatform (not this stand-in's); EVR-Runtime then redirects pnsovr's imports here, so our init exports
// may never run. Idempotent and lock-guarded so either entry point is safe.
static void EnsureInit(void) {
  EnterCriticalSection(&g_lock);
  if (!g_initialized) {
    srand((unsigned)time(NULL) ^ GetCurrentProcessId());
    for (int i = 0; i < 32; ++i) g_nonce[i] = "0123456789abcdef"[rand() & 15];
    g_nonce[32] = 0;
    LoadIdentity();
    g_initialized = 1;
  }
  LeaveCriticalSection(&g_lock);
}

static int PlatformInit(const char* who, const char* appId) {
  EnsureInit();
  Log("%s(app %s): success (stand-in, no Meta services)", who, appId ? appId : "?");
  return 0;  // ovrPlatformInitialize_Success
}
EXPORT int ovr_PlatformInitializeWindows(const char* appId) { return PlatformInit("ovr_PlatformInitializeWindows", appId); }
EXPORT ovrRequest ovr_PlatformInitializeWindowsAsynchronous(const char* appId) {
  PlatformInit("ovr_PlatformInitializeWindowsAsynchronous", appId);
  return Reply(0, false, NULL);
}
EXPORT int ovr_PlatformInitializeWithAccessToken(const char* appId, const char* token) {
  (void)token; return PlatformInit("ovr_PlatformInitializeWithAccessToken", appId);
}
EXPORT int ovr_PlatformInitializeWithAccessTokenAndOptions(const char* appId, const char* token, void* opts) {
  (void)token; (void)opts; return PlatformInit("ovr_PlatformInitializeWithAccessTokenAndOptions", appId);
}
EXPORT int ovr_PlatformInitializeStandaloneAccessToken(const char* token) {
  (void)token; return PlatformInit("ovr_PlatformInitializeStandaloneAccessToken", NULL);
}
EXPORT int ovr_PlatformInitialize(const char* appId) { return PlatformInit("ovr_PlatformInitialize", appId); }
EXPORT int ovr_PlatformInitializeWindowsEx(const char* appId, int a, int b) {
  (void)a; (void)b; return PlatformInit("ovr_PlatformInitializeWindowsEx", appId);
}

EXPORT bool ovr_IsPlatformInitialized(void) { return g_initialized; }
EXPORT ovrID ovr_GetLoggedInUserID(void) { return UserID(); }

// ---------------------------------------------------------------------------
// messages
// ---------------------------------------------------------------------------
EXPORT Message* ovr_PopMessage(void) {
  EnterCriticalSection(&g_lock);
  Message* m = g_head;
  if (m) {
    g_head = m->next;
    if (!g_head) g_tail = NULL;
    m->next = NULL;
  }
  LeaveCriticalSection(&g_lock);
  return m;
}
EXPORT void ovr_FreeMessage(Message* m) { free(m); }
EXPORT uint32_t ovr_Message_GetType(const Message* m) { return m ? m->type : 0; }
EXPORT ovrRequest ovr_Message_GetRequestID(const Message* m) { return m ? m->id : 0; }
EXPORT bool ovr_Message_IsError(const Message* m) { return m && m->error; }
EXPORT void* ovr_Message_GetError(const Message* m) { return m && m->error ? g_error : NULL; }
EXPORT const char* ovr_Message_GetString(const Message* m) { return m && !m->error && m->text ? m->text : ""; }

EXPORT int ovr_Error_GetCode(const void* e) { (void)e; return 1; }
EXPORT int ovr_Error_GetHttpCode(const void* e) { (void)e; return 0; }
EXPORT const char* ovr_Error_GetMessage(const void* e) { (void)e; return kNotAvailable; }

// a message's payload: the empty object, or NULL for an error reply (as Meta's SDK)
#define PAYLOAD(name) EXPORT void* name(const Message* m) { return m && !m->error ? g_empty : NULL; }
PAYLOAD(ovr_Message_GetDestinationArray)
PAYLOAD(ovr_Message_GetOrgScopedID)
PAYLOAD(ovr_Message_GetProductArray)
PAYLOAD(ovr_Message_GetPurchase)
PAYLOAD(ovr_Message_GetPurchaseArray)
PAYLOAD(ovr_Message_GetRoom)
PAYLOAD(ovr_Message_GetRoomInviteNotification)
PAYLOAD(ovr_Message_GetRoomInviteNotificationArray)
PAYLOAD(ovr_Message_GetUser)
PAYLOAD(ovr_Message_GetUserAndRoomArray)
PAYLOAD(ovr_Message_GetUserArray)
PAYLOAD(ovr_Message_GetUserProof)

// ---------------------------------------------------------------------------
// requests: each answered on the next ovr_PopMessage
// ---------------------------------------------------------------------------
#define REQUEST(name, type, text) EXPORT ovrRequest name(void) { ONCE(#name); return Reply(type, false, text); }
#define UNAVAILABLE(name) EXPORT ovrRequest name(void) { ONCE(#name " -> not available"); return Reply(0, true, NULL); }

REQUEST(ovr_Entitlement_GetIsViewerEntitled, MESSAGE_ENTITLEMENT, NULL)
// the logged-in user and org id: resolve the identity (Meta's real ids, else the generated one) before replying
EXPORT ovrRequest ovr_User_GetLoggedInUser(void) { ONCE("ovr_User_GetLoggedInUser"); ResolveIdentity(); return Reply(0, false, NULL); }
EXPORT ovrRequest ovr_User_GetOrgScopedID(ovrID user) { (void)user; ONCE("ovr_User_GetOrgScopedID"); ResolveIdentity(); return Reply(0, false, NULL); }
// pnsovr sends its login only once it holds an access token longer than one character; community servers ignore it.
REQUEST(ovr_User_GetAccessToken, 0, "EchoVR")
REQUEST(ovr_User_GetUserProof, 0, NULL)
REQUEST(ovr_User_GetLoggedInUserFriends, 0, NULL)
REQUEST(ovr_User_GetLoggedInUserRecentlyMetUsersAndRooms, 0, NULL)
REQUEST(ovr_User_GetNextUserArrayPage, 0, NULL)
REQUEST(ovr_User_GetNextUserAndRoomArrayPage, 0, NULL)
REQUEST(ovr_IAP_GetProductsBySKU, 0, NULL)
REQUEST(ovr_IAP_GetViewerPurchases, 0, NULL)
REQUEST(ovr_IAP_GetViewerPurchasesDurableCache, 0, NULL)
REQUEST(ovr_IAP_GetNextProductArrayPage, 0, NULL)
REQUEST(ovr_IAP_GetNextPurchaseArrayPage, 0, NULL)
REQUEST(ovr_Notification_GetRoomInvites, 0, NULL)
REQUEST(ovr_Notification_GetNextRoomInviteNotificationArrayPage, 0, NULL)
REQUEST(ovr_Notification_MarkAsRead, 0, NULL)
REQUEST(ovr_RichPresence_Set, 0, NULL)
REQUEST(ovr_RichPresence_Clear, 0, NULL)
REQUEST(ovr_RichPresence_GetDestinations, 0, NULL)
REQUEST(ovr_RichPresence_GetNextDestinationArrayPage, 0, NULL)
REQUEST(ovr_Room_Leave, 0, NULL)

UNAVAILABLE(ovr_Room_CreateAndJoinPrivate2)
UNAVAILABLE(ovr_Room_Get)
UNAVAILABLE(ovr_Room_GetInvitableUsers2)
UNAVAILABLE(ovr_Room_InviteUser)
UNAVAILABLE(ovr_Room_Join2)
UNAVAILABLE(ovr_Room_KickUser)
UNAVAILABLE(ovr_Room_LaunchInvitableUserFlow)
UNAVAILABLE(ovr_Room_UpdateDataStore)
UNAVAILABLE(ovr_Room_UpdateMembershipLockStatus)
UNAVAILABLE(ovr_Room_UpdateOwner)
UNAVAILABLE(ovr_Room_UpdatePrivateRoomJoinPolicy)
UNAVAILABLE(ovr_IAP_LaunchCheckoutFlow)
UNAVAILABLE(ovr_User_LaunchFriendRequestFlow)

// ---------------------------------------------------------------------------
// accessors on the empty object
// ---------------------------------------------------------------------------
#define EMPTY_ARRAY(T) \
  EXPORT size_t ovr_##T##_GetSize(const void* a) { (void)a; return 0; } \
  EXPORT bool ovr_##T##_HasNextPage(const void* a) { (void)a; return false; } \
  EXPORT void* ovr_##T##_GetElement(const void* a, size_t i) { (void)a; (void)i; return g_empty; }
EMPTY_ARRAY(DestinationArray)
EMPTY_ARRAY(ProductArray)
EMPTY_ARRAY(PurchaseArray)
EMPTY_ARRAY(RoomInviteNotificationArray)
EMPTY_ARRAY(UserAndRoomArray)
EMPTY_ARRAY(UserArray)

#define STRING(name) EXPORT const char* name(void) { return ""; }
STRING(ovr_DataStore_GetValue)
STRING(ovr_Destination_GetApiName)
STRING(ovr_Destination_GetDisplayName)
STRING(ovr_LaunchDetails_GetDeeplinkMessage)
STRING(ovr_LaunchDetails_GetDestinationApiName)
STRING(ovr_LaunchDetails_GetLaunchSource)
STRING(ovr_Product_GetDescription)
STRING(ovr_Product_GetFormattedPrice)
STRING(ovr_Product_GetName)
STRING(ovr_Product_GetSKU)
STRING(ovr_Purchase_GetSKU)
STRING(ovr_User_GetInviteToken)
STRING(ovr_User_GetPresence)
STRING(ovr_User_GetPresenceDeeplinkMessage)

#define VALUE(type, name, v) EXPORT type name(void) { return v; }
VALUE(ovrID, ovr_User_GetID, UserID())
VALUE(ovrID, ovr_OrgScopedID_GetID, OrgID())
VALUE(const char*, ovr_User_GetOculusID, UserName())
VALUE(const char*, ovr_UserProof_GetNonce, g_nonce)
VALUE(ovrID, ovr_Room_GetID, 0)
VALUE(ovrID, ovr_LaunchDetails_GetRoomID, 0)
VALUE(ovrID, ovr_RoomInviteNotification_GetID, 0)
VALUE(ovrID, ovr_RoomInviteNotification_GetRoomID, 0)
VALUE(unsigned long long, ovr_RoomInviteNotification_GetSentTime, 0)
VALUE(int, ovr_LaunchDetails_GetLaunchType, 1)   // ovrLaunchType_Normal
VALUE(int, ovr_Room_GetJoinPolicy, 0)            // ovrRoom_JoinPolicyNone
VALUE(int, ovr_User_GetPresenceStatus, 0)        // ovrUserPresenceStatus_Unknown
VALUE(bool, ovr_Room_GetIsMembershipLocked, false)
VALUE(void*, ovr_ApplicationLifecycle_GetLaunchDetails, g_empty)
VALUE(void*, ovr_Room_GetDataStore, g_empty)
VALUE(void*, ovr_Room_GetOwner, g_empty)
VALUE(void*, ovr_Room_GetUsers, g_empty)
VALUE(void*, ovr_UserAndRoom_GetUser, g_empty)

// ---------------------------------------------------------------------------
// options handles (Echo creates, fills and destroys them)
// ---------------------------------------------------------------------------
#define OPTIONS(T) \
  EXPORT void* ovr_##T##_Create(void) { return calloc(1, 16); } \
  EXPORT void ovr_##T##_Destroy(void* h) { free(h); }
OPTIONS(RichPresenceOptions)
OPTIONS(RoomOptions)

#define NOOPFN(name) EXPORT void name(void) {}
NOOPFN(ovr_RoomOptions_SetOrdering)
NOOPFN(ovr_RichPresenceOptions_SetApiName)
NOOPFN(ovr_RichPresenceOptions_SetCurrentCapacity)
NOOPFN(ovr_RichPresenceOptions_SetDeeplinkMessageOverride)
NOOPFN(ovr_RichPresenceOptions_SetEndTime)
NOOPFN(ovr_RichPresenceOptions_SetExtraContext)
NOOPFN(ovr_RichPresenceOptions_SetInstanceId)
NOOPFN(ovr_RichPresenceOptions_SetIsJoinable)
NOOPFN(ovr_RichPresenceOptions_SetMaxCapacity)
NOOPFN(ovr_RichPresenceOptions_SetStartTime)

// ---------------------------------------------------------------------------
// microphone, VoIP and peer-to-peer packets: present but produce no data (no voice yet)
// ---------------------------------------------------------------------------
EXPORT void* ovr_Microphone_Create(void) { ONCE("ovr_Microphone_Create"); return calloc(1, 16); }
EXPORT void ovr_Microphone_Start(void* h) { (void)h; }
EXPORT void ovr_Microphone_Stop(void* h) { (void)h; }
EXPORT void ovr_Microphone_Destroy(void* h) { free(h); }
EXPORT size_t ovr_Microphone_GetPCM(void* h, int16_t* out, size_t n) { (void)h; (void)out; (void)n; return 0; }

EXPORT void* ovr_Voip_CreateEncoder(void) { return calloc(1, 16); }
EXPORT void* ovr_Voip_CreateDecoder(void) { return calloc(1, 16); }
EXPORT void ovr_Voip_DestroyEncoder(void* h) { free(h); }
EXPORT void ovr_Voip_DestroyDecoder(void* h) { free(h); }
EXPORT size_t ovr_Voip_GetOutputBufferMaxSize(void) { return 4800; }
EXPORT size_t ovr_Voip_GetPCM(ovrID s, int16_t* out, size_t n) { (void)s; (void)out; (void)n; return 0; }
EXPORT size_t ovr_Voip_GetPCMSize(ovrID s) { (void)s; return 0; }
EXPORT size_t ovr_VoipEncoder_GetCompressedData(void* h, uint8_t* out, size_t n) { (void)h; (void)out; (void)n; return 0; }
EXPORT size_t ovr_VoipDecoder_GetDecodedPCM(void* h, float* out, size_t n) { (void)h; (void)out; (void)n; return 0; }
NOOPFN(ovr_VoipEncoder_AddPCM)
NOOPFN(ovr_VoipDecoder_Decode)
NOOPFN(ovr_Voip_Accept)
NOOPFN(ovr_Voip_Start)
NOOPFN(ovr_Voip_Stop)
NOOPFN(ovr_Voip_SetMicrophoneMuted)

EXPORT void* ovr_Net_ReadPacket(void) { return NULL; }
EXPORT bool ovr_Net_SendPacket(void) { return false; }
EXPORT bool ovr_Net_SendPacketToCurrentRoom(void) { return false; }
EXPORT bool ovr_Net_AcceptForCurrentRoom(void) { return false; }
NOOPFN(ovr_Net_CloseForCurrentRoom)
NOOPFN(ovr_Packet_Free)
VALUE(const void*, ovr_Packet_GetBytes, NULL)
VALUE(size_t, ovr_Packet_GetSize, 0)
VALUE(ovrID, ovr_Packet_GetSenderID, 0)

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
EXPORT bool ovrID_FromString(ovrID* out, const char* s) {
  if (!out || !s || !*s) return false;
  char* end;
  *out = strtoull(s, &end, 10);
  return *end == 0;
}

typedef struct {  // OVR_KeyValuePair.h
  const char* key_;
  int valueType_;
  const char* stringValue_;
  int intValue_;
  double doubleValue_;
} ovrKeyValuePair;
EXPORT ovrKeyValuePair ovrKeyValuePair_makeString(const char* key, const char* value) {
  ovrKeyValuePair kv = {key, 0 /* ovrKeyValuePairType_String */, value, 0, 0};
  return kv;
}

EXPORT const char* ovrPlatformInitializeResult_ToString(int v) { return v == 0 ? "SUCCESS" : "UNKNOWN"; }
EXPORT const char* ovrLaunchType_ToString(int v) {
  static const char* names[] = {"UNKNOWN", "NORMAL", "INVITE", "COORDINATED", "DEEPLINK"};
  return v >= 0 && v < 5 ? names[v] : "UNKNOWN";
}
EXPORT const char* ovrRoomJoinPolicy_ToString(int v) {
  static const char* names[] = {"NONE", "EVERYONE", "FRIENDS_OF_MEMBERS", "FRIENDS_OF_OWNER", "INVITED_USERS"};
  return v >= 0 && v < 5 ? names[v] : "UNKNOWN";
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    InitializeCriticalSection(&g_lock);
    InitializeCriticalSection(&g_idLock);
    g_self = inst;
    char path[MAX_PATH] = {};
    GetModuleFileNameA(inst, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    size_t n = slash ? (size_t)(slash - path + 1) : 0;
    memcpy(g_dir, path, n);
    g_dir[n] = 0;
    snprintf(g_logPath, sizeof g_logPath, "%sovrplatform_standin.log", g_dir);
    EnsureInit();
    Log("ovrplatform stand-in loaded (%s)", g_override ? "identity from ovr_user.txt" : "identity resolves on first use");
  }
  return TRUE;
}
