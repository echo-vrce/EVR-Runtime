// PC backend for login/ovr_platform.h. See that header for the why.
#include "login/ovr_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

#include <windows.h>

#include "evr/core.h"
#include "evr/seh.h"
#include "login/meta_replies.h"

namespace evr_platform {
namespace {

// ---------------------------------------------------------------------------
// the stand-in DLL (runtime/ovrplatform/evr_ovrplatform.dll), shipped next to evr-runtime.dll
// ---------------------------------------------------------------------------
HMODULE g_helper = nullptr;
bool g_helperTried = false;

// Load evr_ovrplatform.dll from this module's own directory (next to evr-runtime.dll). Resolved once, and only from
// Install() -- never from the loader notification, which holds the loader lock (LoadLibrary there could deadlock).
HMODULE Helper() {
  if (g_helperTried) return g_helper;
  g_helperTried = true;
  wchar_t path[MAX_PATH] = {};
  HMODULE self = nullptr;
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&Helper), &self) &&
      GetModuleFileNameW(self, path, MAX_PATH)) {
    if (wchar_t* slash = wcsrchr(path, L'\\')) slash[1] = 0;
  } else {
    path[0] = 0;
  }
  wchar_t dll[MAX_PATH];
  _snwprintf(dll, MAX_PATH, L"%sevr_ovrplatform.dll", path);
  g_helper = LoadLibraryW(dll);
  if (g_helper == nullptr)
    evr::Log(evr::LogLevel::Warning, "[EVR.OVR] could not load evr_ovrplatform.dll (err %lu); OVR login may be refused",
             GetLastError());
  else
    evr::Log(evr::LogLevel::Info, "[EVR.OVR] evr_ovrplatform stand-in loaded");
  return g_helper;
}

// ---------------------------------------------------------------------------
// entitlement pin (belt-and-braces: the stand-in already reports entitled)
// ---------------------------------------------------------------------------
// pnsovr.dll CheckEntitlement at RVA 0x96f70: mov [rsp+20h],rbx; push r14; sub rsp,30h; xor edx,edx; lea r8,[rip+..].
constexpr std::uint32_t kCheckRva = 0x96f70;
constexpr std::uint8_t kCheckPrologue[16] = {0x48, 0x89, 0x5C, 0x24, 0x20, 0x41, 0x56, 0x48,
                                             0x83, 0xEC, 0x30, 0x33, 0xD2, 0x4C, 0x8D, 0x05};
constexpr std::uint8_t kForceEntitled[6] = {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3};  // mov eax,1 ; ret

void ForceEntitled(HMODULE pnsovr) {
  auto target = reinterpret_cast<std::uint8_t*>(pnsovr) + kCheckRva;
  if (!evr::IsReadable(target, sizeof(kCheckPrologue)) ||
      !evr::CheckBytes(target, kCheckPrologue, sizeof(kCheckPrologue))) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVR] pnsovr entitlement prologue mismatch at +0x%x; left as-is", kCheckRva);
    return;
  }
  DWORD old = 0;
  if (!VirtualProtect(target, sizeof(kForceEntitled), PAGE_EXECUTE_READWRITE, &old)) return;
  std::memcpy(target, kForceEntitled, sizeof(kForceEntitled));
  VirtualProtect(target, sizeof(kForceEntitled), old, &old);
  FlushInstructionCache(GetCurrentProcess(), target, sizeof(kForceEntitled));
  evr::Log(evr::LogLevel::Info, "[EVR.OVR] pnsovr entitlement pinned to entitled");
}

// ---------------------------------------------------------------------------
// import redirect: point pnsovr's LibOVRPlatform64_1.dll imports at the stand-in
// ---------------------------------------------------------------------------
bool NameIs(const char* a, const char* want) {  // case-insensitive ASCII compare
  for (; *a && *want; ++a, ++want) {
    char ca = *a, cw = *want;
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cw >= 'A' && cw <= 'Z') cw = static_cast<char>(cw - 'A' + 'a');
    if (ca != cw) return false;
  }
  return *a == *want;
}

// Rewrite one IAT slot (8 bytes) to fn, with the page briefly made writable.
void PatchSlot(void* slot, void* fn) {
  DWORD old = 0;
  if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return;
  *reinterpret_cast<void**>(slot) = fn;
  VirtualProtect(slot, sizeof(void*), old, &old);
}

// pnsovr's IAT slot for one LibOVRPlatform64_1.dll import, or null.
void* FindImportSlot(HMODULE pnsovr, const char* symbol) {
  auto base = reinterpret_cast<std::uint8_t*>(pnsovr);
  auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
  auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
  const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (dir.VirtualAddress == 0 || dir.Size == 0) return nullptr;
  for (auto desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name != 0; ++desc) {
    if (!NameIs(reinterpret_cast<const char*>(base + desc->Name), "LibOVRPlatform64_1.dll")) continue;
    if (desc->OriginalFirstThunk == 0) return nullptr;
    auto names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
    auto iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
    for (; names->u1.AddressOfData != 0; ++names, ++iat) {
      if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;
      auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      if (NameIs(reinterpret_cast<const char*>(ibn->Name), symbol)) return &iat->u1.Function;
    }
    return nullptr;
  }
  return nullptr;
}

// Walk pnsovr's import directory; for the LibOVRPlatform64_1.dll descriptor, redirect every named import whose symbol
// the stand-in exports. Returns the number of slots redirected. Safe from the loader notification: VirtualProtect +
// pointer writes only, no allocation or thread suspension.
int RedirectImports(HMODULE pnsovr, HMODULE helper) {
  auto base = reinterpret_cast<std::uint8_t*>(pnsovr);
  auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
  auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
  const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (dir.VirtualAddress == 0 || dir.Size == 0) return 0;

  int found = 0, hit = 0, miss = 0;
  for (auto desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name != 0; ++desc) {
    const char* dllName = reinterpret_cast<const char*>(base + desc->Name);
    if (!NameIs(dllName, "LibOVRPlatform64_1.dll")) continue;
    found = 1;
    // Names come from OriginalFirstThunk (the unbound copy); the IAT we overwrite is FirstThunk. If there is no
    // OriginalFirstThunk, names and IAT share FirstThunk, but by load-notification time it holds addresses, not names.
    auto names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk
                                                                                        : desc->FirstThunk));
    auto iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
    for (; names->u1.AddressOfData != 0; ++names, ++iat) {
      if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;  // ordinal import: Oculus exports by name, so skip
      auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      if (FARPROC fn = GetProcAddress(helper, ibn->Name)) {
        PatchSlot(&iat->u1.Function, reinterpret_cast<void*>(fn));
        ++hit;
      } else {
        ++miss;
      }
    }
    break;
  }
  if (!found)
    evr::Log(evr::LogLevel::Warning, "[EVR.OVR] pnsovr has no LibOVRPlatform64_1.dll import; redirect skipped");
  else
    evr::Log(evr::LogLevel::Info, "[EVR.OVR] redirected %d pnsovr platform imports to the stand-in%s", hit,
             miss ? " (some symbols missing)" : "");
  return hit;
}

// ---------------------------------------------------------------------------
// ovr_PopMessage pin: pnsovr does not import ovr_PopMessage. Its platform-init helper (RVA 0x985c0) resolves it with
// GetProcAddress on Meta's LibOVRPlatform64_1.dll into a .data function pointer, and Update pops through that pointer.
// The import redirect never touches it, so pnsovr drained Meta's queue and never saw the stand-in's replies: the
// GetLoggedInUser / GetOrgScopedID / GetAccessToken callbacks never ran, the org-scoped id stayed at its initial 0
// and the engine created "OVR-ORG-0". The resolver only calls GetProcAddress while the slot is null, so pre-filling
// it with the stand-in's ovr_PopMessage routes every reply (by request id) to pnsovr's callbacks.
// ---------------------------------------------------------------------------
// 0x9864a: cmp qword ptr [rip+disp32], 0 ; jne  -> the slot
// 0x98654: lea rdx, [rip+disp32]             -> "ovr_PopMessage"
// 0x98664: mov qword ptr [rip+disp32], rax   -> the same slot
constexpr std::uint32_t kPopCmpRva = 0x9864a;
constexpr std::uint32_t kPopNameRva = 0x98654;
constexpr std::uint32_t kPopStoreRva = 0x98664;

std::int32_t Disp32(const std::uint8_t* p) {
  std::int32_t d;
  std::memcpy(&d, p, sizeof(d));
  return d;
}

bool PinPopMessage(HMODULE pnsovr, void* pop, const char* to) {
  auto base = reinterpret_cast<std::uint8_t*>(pnsovr);
  const std::uint8_t* cmp = base + kPopCmpRva;
  const std::uint8_t* lea = base + kPopNameRva;
  const std::uint8_t* store = base + kPopStoreRva;
  if (!evr::IsReadable(cmp, 9) || !evr::IsReadable(lea, 7) || !evr::IsReadable(store, 7) || cmp[0] != 0x48 ||
      cmp[1] != 0x83 || cmp[2] != 0x3D || cmp[7] != 0x00 || cmp[8] != 0x75 || lea[0] != 0x48 || lea[1] != 0x8D ||
      lea[2] != 0x15 || store[0] != 0x48 || store[1] != 0x89 || store[2] != 0x05) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVR] pnsovr ovr_PopMessage resolver mismatch at +0x%x; left as-is",
             kPopCmpRva);
    return false;
  }
  auto slot = const_cast<std::uint8_t*>(cmp + 8 + Disp32(cmp + 3));
  const char* name = reinterpret_cast<const char*>(lea + 7 + Disp32(lea + 3));
  static const char kName[] = "ovr_PopMessage";
  if (store + 7 + Disp32(store + 3) != slot || !evr::IsReadable(name, sizeof(kName)) ||
      std::memcmp(name, kName, sizeof(kName)) != 0 || !evr::IsReadable(slot, sizeof(void*))) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVR] pnsovr ovr_PopMessage slot not confirmed; left as-is");
    return false;
  }
  if (pop == nullptr) return false;
  PatchSlot(slot, pop);
  evr::Log(evr::LogLevel::Info, "[EVR.OVR] pnsovr ovr_PopMessage pinned to %s (+0x%x)", to,
           static_cast<unsigned>(slot - base));
  return true;
}

// ---------------------------------------------------------------------------
// Meta's platform with a time limit on the replies a login waits for (login/meta_replies.h).
// ---------------------------------------------------------------------------
MetaReplies g_replies;

std::uint64_t GuardAskName() { return g_replies.AskName(GetTickCount64()); }
std::uint64_t GuardAskOrg(std::uint64_t app) { return g_replies.AskOrg(app, GetTickCount64()); }
std::uint64_t GuardAskToken() { return g_replies.AskToken(GetTickCount64()); }
std::uint64_t GuardAskProof() { return g_replies.AskProof(GetTickCount64()); }
void* GuardPop() { return g_replies.Pop(GetTickCount64()); }
void GuardFree(void* m) { g_replies.Free(m); }
std::uint64_t GuardRequestId(void* m) { return g_replies.RequestId(m); }
std::uint32_t GuardType(void* m) { return g_replies.Type(m); }
bool GuardIsError(void* m) { return g_replies.IsError(m); }
void* GuardError(void* m) { return g_replies.Error(m); }
const char* GuardErrorText(void* h) { return g_replies.ErrorText(h); }
const char* GuardString(void* m) { return g_replies.String(m); }
void* GuardUser(void* m) { return g_replies.User(m); }
const char* GuardUserName(void* h) { return g_replies.UserName(h); }
void* GuardOrg(void* m) { return g_replies.Org(m); }
std::uint64_t GuardOrgId(void* h) { return g_replies.OrgId(h); }
void* GuardProof(void* m) { return g_replies.Proof(m); }
const char* GuardNonce(void* h) { return g_replies.Nonce(h); }

// The ids Meta gave before, per Windows user: %LOCALAPPDATA%\EVR-Runtime\ovr_meta_users.txt ("" without LOCALAPPDATA).
std::wstring MetaUsersPath() {
  wchar_t base[MAX_PATH] = {};
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return L"";
  const std::wstring dir = std::wstring(base) + L"\\EVR-Runtime";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir + L"\\ovr_meta_users.txt";
}

std::vector<MetaUser> LoadMetaUsers() {
  std::string text;
  const std::wstring path = MetaUsersPath();
  if (FILE* f = path.empty() ? nullptr : _wfopen(path.c_str(), L"rb")) {
    char buf[1024];
    for (std::size_t n; text.size() < 65536 && (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    std::fclose(f);
  }
  return ParseMetaUsers(text);
}

void SaveMetaUser(const MetaUser& user) {
  const std::wstring path = MetaUsersPath(), tmp = path + L".tmp";
  const std::string text = FormatMetaUsers(WithMetaUser(LoadMetaUsers(), user));
  FILE* f = path.empty() ? nullptr : _wfopen(tmp.c_str(), L"wb");
  bool ok = f != nullptr && std::fwrite(text.data(), 1, text.size(), f) == text.size();
  if (f != nullptr) ok = std::fclose(f) == 0 && ok;
  ok = ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
  if (!ok) evr::Log(evr::LogLevel::Warning, "[EVR.OVR] could not save this player's Meta id (err %lu)", GetLastError());
}

// Puts the guard between pnsovr and Meta: all of it, or (when anything is not as expected) nothing.
void GuardMeta(HMODULE pnsovr, HMODULE meta, std::uint64_t appId) {
  MetaFns real;
  struct Wrap {
    const char* symbol;
    void* real;  // where Meta's function goes
    void* ours;
  };
#define WRAP(symbol, field, guard) {symbol, &real.field, reinterpret_cast<void*>(&guard)}
  const Wrap wraps[] = {
      WRAP("ovr_User_GetLoggedInUser", askName, GuardAskName),
      WRAP("ovr_User_GetOrgScopedID", askOrg, GuardAskOrg),
      WRAP("ovr_User_GetAccessToken", askToken, GuardAskToken),
      WRAP("ovr_User_GetUserProof", askProof, GuardAskProof),
      WRAP("ovr_FreeMessage", free, GuardFree),
      WRAP("ovr_Message_GetRequestID", requestId, GuardRequestId),
      WRAP("ovr_Message_GetType", type, GuardType),
      WRAP("ovr_Message_IsError", isError, GuardIsError),
      WRAP("ovr_Message_GetError", error, GuardError),
      WRAP("ovr_Error_GetMessage", errorText, GuardErrorText),
      WRAP("ovr_Message_GetString", string, GuardString),
      WRAP("ovr_Message_GetUser", user, GuardUser),
      WRAP("ovr_User_GetOculusID", userName, GuardUserName),
      WRAP("ovr_Message_GetOrgScopedID", org, GuardOrg),
      WRAP("ovr_OrgScopedID_GetID", orgId, GuardOrgId),
      WRAP("ovr_Message_GetUserProof", proof, GuardProof),
      WRAP("ovr_UserProof_GetNonce", nonce, GuardNonce),
  };
#undef WRAP
  void* slots[std::size(wraps)] = {};
  for (std::size_t i = 0; i < std::size(wraps); ++i) {
    const FARPROC fn = GetProcAddress(meta, wraps[i].symbol);
    std::memcpy(wraps[i].real, &fn, sizeof(fn));
    slots[i] = FindImportSlot(pnsovr, wraps[i].symbol);
    if (fn == nullptr || slots[i] == nullptr) {
      evr::Log(evr::LogLevel::Warning, "[EVR.OVR] no time limit on Meta's replies: %s not found", wraps[i].symbol);
      return;
    }
  }
  const FARPROC pop = GetProcAddress(meta, "ovr_PopMessage");
  std::memcpy(&real.pop, &pop, sizeof(pop));
  if (!real.Complete()) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVR] no time limit on Meta's replies: ovr_PopMessage not found");
    return;
  }
  MetaUser user;
  user.app = appId;
  for (const MetaUser& u : LoadMetaUsers())
    if (u.app == appId) user = u;
  const bool saved = user.org != 0;
  g_replies.Start(real, user, [](bool warning, const std::string& line) {
    evr::Log(warning ? evr::LogLevel::Warning : evr::LogLevel::Info, "[EVR.OVR] %s", line.c_str());
  }, &SaveMetaUser);
  if (!PinPopMessage(pnsovr, reinterpret_cast<void*>(&GuardPop), "the guard on Meta's replies")) return;
  for (std::size_t i = 0; i < std::size(wraps); ++i) PatchSlot(slots[i], wraps[i].ours);
  evr::Log(evr::LogLevel::Info, "[EVR.OVR] a login waits at most %llu s for each of Meta's replies (org-scoped id saved: %s)",
           static_cast<unsigned long long>(kReplyWaitMs / 1000), saved ? "yes" : "no");
}

// ---------------------------------------------------------------------------
// Meta's platform or the stand-in: decided once, at pnsovr's first identity call.
//
// Meta's Oculus service only serves a user to an echovr.exe it trusts: one launched from the player's installed
// store copy (<Oculus library>\Software\ready-at-dawn-echo-arena). Anywhere else its signature check fails
// ("App running from non-trusted source", Oculus Service log) and every user call after it is refused with "Must call
// get_signature first", which is what made pnsovr refuse login. From the store copy the same exe gets the player's
// real Oculus account (name, app-scoped and OVR-ORG id), friends and entitlement.
//
// So pnsovr is left on Meta's platform until RadPluginMain's first identity call, ovr_GetLoggedInUserID (after Meta's
// init and the entitlement check, before any user request is sent). That one import slot points at DecideUserId,
// which asks Meta's real function: a non-zero id keeps Meta's platform for everything (real identity), with a time limit on its replies (GuardMeta);
// zero switches every import (and the ovr_PopMessage pointer) to the stand-in, which supplies its own identity.
// "ovr_standin": "always" in plugins\config.json skips the decision and uses the stand-in from the start.
// ---------------------------------------------------------------------------
using GetIdFn = std::uint64_t (*)();

bool g_done = false;
bool g_alwaysStandin = false;
HMODULE g_pnsovr = nullptr;
void* g_idSlot = nullptr;
volatile LONG g_decided = 0;

void UseStandin(HMODULE pnsovr) {
  if (g_helper != nullptr && RedirectImports(pnsovr, g_helper) > 0)
    PinPopMessage(pnsovr, reinterpret_cast<void*>(GetProcAddress(g_helper, "ovr_PopMessage")), "the stand-in");
}

std::uint64_t DecideUserId() {
  HMODULE meta = GetModuleHandleW(L"LibOVRPlatform64_1.dll");
  auto real = meta ? reinterpret_cast<GetIdFn>(GetProcAddress(meta, "ovr_GetLoggedInUserID")) : nullptr;
  if (InterlockedExchange(&g_decided, 1) != 0) {
    // A second call raced the first decision: answer from whatever the slot points at now.
    auto now = *reinterpret_cast<GetIdFn volatile*>(g_idSlot);
    return now != &DecideUserId ? now() : (real ? real() : 0);
  }
  std::uint64_t id = 0;
  if (real != nullptr) {
    EVR_TRY { id = real(); }
    EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { id = 0; }
  }
  if (id != 0) {
    PatchSlot(g_idSlot, reinterpret_cast<void*>(real));
    evr::Log(evr::LogLevel::Info,
             "[EVR.OVR] Meta's platform has a signed-in Oculus user (app-scoped %llu): using it, not the stand-in",
             static_cast<unsigned long long>(id));
    GuardMeta(g_pnsovr, meta, id);
    return id;
  }
  evr::Log(evr::LogLevel::Info,
           "[EVR.OVR] Meta's platform has no signed-in user (echovr.exe is not running from the Oculus store install, "
           "or Oculus is not signed in): switching pnsovr to the stand-in");
  UseStandin(g_pnsovr);
  auto standin = g_helper ? reinterpret_cast<GetIdFn>(GetProcAddress(g_helper, "ovr_GetLoggedInUserID")) : nullptr;
  return standin ? standin() : 0;
}

// Arm a freshly mapped (or already present) pnsovr: pin entitled, then either the stand-in right away ("always", or
// when the decision slot cannot be found) or the decision slot. The helper is pre-loaded by Install(); from the
// loader notification we only read g_helper and do VirtualProtect + pointer writes.
void ArmPnsovr(HMODULE pnsovr) {
  if (g_done || pnsovr == nullptr) return;
  g_done = true;
  ForceEntitled(pnsovr);
  if (g_helper == nullptr) return;
  if (!g_alwaysStandin) {
    g_pnsovr = pnsovr;
    g_idSlot = FindImportSlot(pnsovr, "ovr_GetLoggedInUserID");
    if (g_idSlot != nullptr) {
      PatchSlot(g_idSlot, reinterpret_cast<void*>(&DecideUserId));
      evr::Log(evr::LogLevel::Info, "[EVR.OVR] pnsovr stays on Meta's platform until its first user query");
      return;
    }
    evr::Log(evr::LogLevel::Warning, "[EVR.OVR] pnsovr ovr_GetLoggedInUserID import not found; using the stand-in");
  }
  UseStandin(pnsovr);
}

// ---------------------------------------------------------------------------
// loader notification (fires under the loader lock the moment a DLL is mapped)
// ---------------------------------------------------------------------------
struct UnicodeString {
  USHORT length, maximum;
  PWSTR buffer;
};
struct DllNotificationData {
  ULONG flags;
  const UnicodeString* fullName;
  const UnicodeString* baseName;
  PVOID base;
  ULONG size;
};
constexpr ULONG kDllLoaded = 1;

bool IsPnsovr(const UnicodeString& n) {
  const wchar_t kName[] = L"pnsovr.dll";
  const std::size_t want = (sizeof(kName) / sizeof(wchar_t)) - 1;  // 10
  if (n.buffer == nullptr || n.length / sizeof(wchar_t) != want) return false;
  for (std::size_t i = 0; i < want; ++i) {
    wchar_t c = n.buffer[i];
    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    if (c != kName[i]) return false;
  }
  return true;
}

void CALLBACK OnDll(ULONG reason, const DllNotificationData* data, PVOID) {
  if (reason != kDllLoaded || data == nullptr || data->baseName == nullptr || data->base == nullptr) return;
  if (IsPnsovr(*data->baseName)) ArmPnsovr(static_cast<HMODULE>(data->base));
}

}  // namespace

bool Install(bool alwaysStandin) {
  g_alwaysStandin = alwaysStandin;
  using Callback = void(CALLBACK*)(ULONG, const DllNotificationData*, PVOID);
  using Register = LONG(NTAPI*)(ULONG, Callback, PVOID, PVOID*);
  Helper();  // pre-load the stand-in here, in a normal context: never from the loader-lock-held notification below.
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  auto reg = ntdll ? reinterpret_cast<Register>(GetProcAddress(ntdll, "LdrRegisterDllNotification")) : nullptr;
  static PVOID cookie = nullptr;
  const bool watching = reg != nullptr && reg(0, &OnDll, nullptr, &cookie) >= 0;
  // pnsovr is normally loaded later by the engine, but arm it now if it is already mapped (e.g. a re-login).
  if (HMODULE pnsovr = GetModuleHandleW(L"pnsovr.dll")) ArmPnsovr(pnsovr);
  evr::Log(watching ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.OVR] platform stand-in watch %s",
           watching ? "armed" : "FAILED (no loader notifications); OVR login may be refused");
  return watching;
}

}  // namespace evr_platform
