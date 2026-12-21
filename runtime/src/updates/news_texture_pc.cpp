// The UPDATES card's art from the runtime release (news_texture.h), PC side.
#include "updates/updates.h"

#include <windows.h>

#include <cstdio>
#include <string>

#include "evr/core.h"
#include "evr/resources.h"
#include "friends/friends_package.h"
#include "updates/news_texture.h"

namespace evr_updates {
namespace {

std::string g_news;  // the release's texture; written once before the transform is registered

bool ServeNews(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void*) {
  *out = g_news.data();
  *outSize = g_news.size();
  return true;
}

std::string ModuleDir() {
  HMODULE self = nullptr;
  char path[MAX_PATH] = {};
  if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCSTR>(&ServeNews), &self) ||
      GetModuleFileNameA(self, path, MAX_PATH) == 0)
    return {};
  std::string p(path);
  return p.substr(0, p.find_last_of("\\/"));
}

}  // namespace

void InstallNewsTexture() {
  const std::string path = ModuleDir() + "\\" + evr_news::kFile;
  std::string bytes;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[65536];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) bytes.append(buf, n);
    std::fclose(f);
  } else {
    evr::Log(evr::LogLevel::Info, "[EVR.UPDATES] no update art in this release: the stock UPDATE NEWS shows");
    return;
  }
  std::string why;
  if (!evr_news::Fits(bytes, &why)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.UPDATES] %s not used: %s", path.c_str(), why.c_str());
    return;
  }
  g_news = std::move(bytes);
  const bool ok = evr::RegisterResourceTransform(nevr_friends_package::kTexturePayloadType, evr_news::kNewsTexture, &ServeNews,
                                                 nullptr, "release update art");
  evr::Log(ok ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.UPDATES] update art from the release %s",
           ok ? "served" : "NOT served");
}

}  // namespace evr_updates
