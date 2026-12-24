#include "friends/menu_friends_avatars.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "evr/symbol.h"
#include "friends/friends_canvas.h"
#include "friends/friends_panel_platform.h"
#include "friends/menu_friends_pack.h"

namespace nevr_menu_friends_avatars {
namespace {

using nevr_friends_platform::Level;
using nevr_friends_platform::Log;

constexpr int kSide = nevr_friends_platform::kPictureSide;
constexpr std::uint64_t kRetryMs = 60000;    // a picture that did not load
constexpr std::uint64_t kReleasedMs = 1000;  // a texture nobody shows is given to another player only after this long
constexpr std::uint64_t kCheckMs = 100;

// The panel actor (SEASON INFO) draws the rows; the pop-up actor (SUPPORT & SOCIAL) draws the profile.
constexpr std::uint64_t kPanelActor = 0x9E0BF5FE92ABA570ULL;
constexpr std::uint64_t kPopupActor = 0x3DC5205E08A99CA4ULL;

// The profile pop-up's avatar is its banner sprite, which keeps its stock name.
constexpr std::uint64_t kProfileElement = evr::Symbol64("social");

using Pixels = std::shared_ptr<const std::vector<std::uint8_t>>;

// ---- state ----

// The textures of the pictures set: the first is the placeholder and never changes, the others hold one player's picture
// each and are handed out to whoever is on screen. A texture's name is read again only once nothing shows it any more.
struct Texture {
  std::uint64_t name = 0;
  std::uint64_t player = 0;      // 0: never used
  std::uint64_t releasedMs = 0;  // when the last element stopped showing it
};

// One picture element and what it shows, for one generation of the element.
struct Spot {
  std::uint64_t generation = 0;
  int texture = -1;  // index in State::textures; -1: the canvas's own (the runtime has not set it yet)
};

// What the pictures keep between frames; a function-local static (the Quest sentinel may carry no dynamic initializer).
struct State {
  std::mutex mutex;
  std::map<std::uint64_t, Pixels> byPlayer;         // filled by the worker
  std::map<std::uint64_t, std::uint64_t> retryAt;   // player -> when to ask for the picture again
  std::uint64_t profileWanted = 0;
  std::atomic<bool> working{false};
  // The game-loop thread's alone:
  std::vector<Texture> textures;
  std::map<std::uint64_t, Spot> spots;  // by element
  std::uint64_t nextCheckMs = 0;
};

State& S() {
  static State state;
  return state;
}

// ---- fetch ----

// A Discord avatar URL asked for as a 128 px PNG (animated and webp avatars included); other URLs as they are.
std::string AsPng128(std::string url) {
  if (url.find("discordapp") == std::string::npos && url.find("discord.com") == std::string::npos) return url;
  const std::size_t q = url.find('?');
  if (q != std::string::npos) url.resize(q);
  for (const char* ext : {".gif", ".webp", ".jpg", ".jpeg"}) {
    const std::size_t at = url.rfind(ext);
    if (at != std::string::npos && at + std::strlen(ext) == url.size()) url.replace(at, std::strlen(ext), ".png");
  }
  return url + "?size=128";
}

// ---- PNG to the picture ----

std::uint32_t Be32(const std::uint8_t* p) { return (std::uint32_t{p[0]} << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

// 8-bit grey, RGB, palette, grey-alpha and RGBA, not interlaced: what Discord serves. Returns false for anything else.
bool DecodePng(const std::string& file, int* width, int* height, std::vector<std::uint8_t>* rgba) {
  const auto* b = reinterpret_cast<const std::uint8_t*>(file.data());
  static const std::uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (file.size() < 8 || std::memcmp(b, kSig, 8) != 0) return false;
  int w = 0, h = 0, depth = 0, colour = -1, interlace = 0;
  std::vector<std::uint8_t> idat, palette, trns;
  for (std::size_t at = 8; at + 12 <= file.size();) {
    const std::uint32_t len = Be32(b + at);
    if (at + 12 + len > file.size()) return false;
    const std::string type(reinterpret_cast<const char*>(b + at + 4), 4);
    const std::uint8_t* d = b + at + 8;
    if (type == "IHDR" && len >= 13) {
      w = static_cast<int>(Be32(d));
      h = static_cast<int>(Be32(d + 4));
      depth = d[8];
      colour = d[9];
      interlace = d[12];
    } else if (type == "PLTE") {
      palette.assign(d, d + len);
    } else if (type == "tRNS") {
      trns.assign(d, d + len);
    } else if (type == "IDAT") {
      idat.insert(idat.end(), d, d + len);
    } else if (type == "IEND") {
      break;
    }
    at += 12 + len;
  }
  const int channels = colour == 0 ? 1 : colour == 2 ? 3 : colour == 3 ? 1 : colour == 4 ? 2 : colour == 6 ? 4 : 0;
  if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || depth != 8 || channels == 0 || interlace != 0) return false;
  const std::size_t stride = static_cast<std::size_t>(w) * channels;
  std::vector<std::uint8_t> raw((stride + 1) * h);
  z_stream z{};
  if (inflateInit(&z) != Z_OK) return false;
  z.next_in = idat.data();
  z.avail_in = static_cast<uInt>(idat.size());
  z.next_out = raw.data();
  z.avail_out = static_cast<uInt>(raw.size());
  const int rc = inflate(&z, Z_FINISH);
  inflateEnd(&z);
  if (rc != Z_STREAM_END || z.avail_out != 0) return false;
  std::vector<std::uint8_t> px(stride * h);
  for (int y = 0; y < h; ++y) {
    const std::uint8_t filter = raw[y * (stride + 1)];
    const std::uint8_t* src = &raw[y * (stride + 1) + 1];
    std::uint8_t* cur = &px[y * stride];
    const std::uint8_t* up = y > 0 ? &px[(y - 1) * stride] : nullptr;
    for (std::size_t x = 0; x < stride; ++x) {
      const int a = x >= static_cast<std::size_t>(channels) ? cur[x - channels] : 0;
      const int u = up != nullptr ? up[x] : 0;
      const int c = (up != nullptr && x >= static_cast<std::size_t>(channels)) ? up[x - channels] : 0;
      int v = src[x];
      switch (filter) {
        case 0: break;
        case 1: v += a; break;
        case 2: v += u; break;
        case 3: v += (a + u) / 2; break;
        case 4: {
          const int p = a + u - c, pa = std::abs(p - a), pb = std::abs(p - u), pc = std::abs(p - c);
          v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? u : c);
          break;
        }
        default: return false;
      }
      cur[x] = static_cast<std::uint8_t>(v);
    }
  }
  rgba->resize(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
    const std::uint8_t* s = &px[i * channels];
    std::uint8_t* o = &(*rgba)[i * 4];
    switch (colour) {
      case 0: o[0] = o[1] = o[2] = s[0]; o[3] = 255; break;
      case 2: o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = 255; break;
      case 3: {
        const std::size_t k = s[0];
        if (3 * k + 2 >= palette.size()) return false;
        o[0] = palette[3 * k]; o[1] = palette[3 * k + 1]; o[2] = palette[3 * k + 2];
        o[3] = k < trns.size() ? trns[k] : 255;
        break;
      }
      case 4: o[0] = o[1] = o[2] = s[0]; o[3] = s[1]; break;
      default: o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = s[3]; break;
    }
  }
  *width = w;
  *height = h;
  return true;
}

// The engine reads the slot's pixels as linear colour and gamma-encodes them for display, so an sRGB picture written
// as it is shows washed out: each channel goes through the sRGB decode first.
std::uint8_t SrgbToLinear(unsigned c) {
  static const std::array<std::uint8_t, 256> table = [] {
    std::array<std::uint8_t, 256> t{};
    for (int i = 0; i < 256; ++i) {
      const double v = i / 255.0;
      const double l = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
      t[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(std::lround(l * 255.0));
    }
    return t;
  }();
  return table[std::min(c, 255u)];
}

// Box-filtered to kPictureSide square and blended onto the avatar slate (a transparent pixel shows the slate), each
// channel decoded from sRGB to linear: RGBA, row by row (friends_panel_platform.h, ServePicture).
std::vector<std::uint8_t> ToPicture(int w, int h, const std::vector<std::uint8_t>& rgba) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(kSide) * kSide * 4);
  for (int y = 0; y < kSide; ++y) {
    for (int x = 0; x < kSide; ++x) {
      const int x0 = x * w / kSide, x1 = std::max(x0 + 1, (x + 1) * w / kSide);
      const int y0 = y * h / kSide, y1 = std::max(y0 + 1, (y + 1) * h / kSide);
      unsigned sum[4] = {0, 0, 0, 0}, n = 0;
      for (int yy = y0; yy < y1; ++yy) {
        for (int xx = x0; xx < x1; ++xx) {
          const std::uint8_t* s = &rgba[(static_cast<std::size_t>(yy) * w + xx) * 4];
          for (int k = 0; k < 4; ++k) sum[k] += s[k];
          ++n;
        }
      }
      const unsigned alpha = sum[3] / n;
      const std::uint8_t slate[3] = {0x33, 0x3D, 0x49};  // R, G, B
      std::uint8_t* o = &out[(static_cast<std::size_t>(y) * kSide + x) * 4];
      for (int k = 0; k < 3; ++k) o[k] = SrgbToLinear((sum[k] / n * alpha + slate[k] * (255 - alpha)) / 255);
      o[3] = 255;
    }
  }
  return out;
}

struct Wanted {
  std::uint64_t player;
  std::string url;
};

void Fetch(std::vector<Wanted> wanted) {
  State& s = S();
  std::size_t loaded = 0;
  for (const Wanted& w : wanted) {
    const nevr_friends_platform::HttpReply image = nevr_friends_platform::Http("GET", AsPng128(w.url), "", "");
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
    Pixels picture;
    if (image.ok && image.status == 200 && DecodePng(image.body, &width, &height, &rgba))
      picture = std::make_shared<const std::vector<std::uint8_t>>(ToPicture(width, height, rgba));
    else
      Log(Level::Info, "[NEVR.MENU] friends panel avatar not loaded status=%ld bytes=%zu", image.status, image.body.size());
    std::lock_guard<std::mutex> lock(s.mutex);
    if (picture != nullptr) {
      s.byPlayer[w.player] = std::move(picture);
      ++loaded;
    } else {
      s.retryAt[w.player] = nevr_friends_platform::NowMs() + kRetryMs;
    }
  }
  Log(Level::Info, "[NEVR.MENU] friends panel avatars wanted=%zu loaded=%zu", wanted.size(), loaded);
  s.working = false;
}

bool Held(int texture) {
  for (const auto& spot : S().spots)
    if (spot.second.texture == texture) return true;
  return false;
}

// The texture for `player`: the one that has their picture, else the free one released longest ago; 0 (the placeholder)
// while there is none.
int TextureFor(std::uint64_t player, std::uint64_t now) {
  std::vector<Texture>& all = S().textures;
  int best = 0;
  for (int i = 1; i < static_cast<int>(all.size()); ++i) {
    if (all[i].player == player) return i;
    if (Held(i) || (all[i].player != 0 && now - all[i].releasedMs < kReleasedMs)) continue;
    if (best == 0 || all[i].releasedMs < all[best].releasedMs) best = i;
  }
  return best;
}

void Show(std::uint64_t actor, std::uint64_t element, std::uint64_t player, std::uint64_t now) {
  State& s = S();
  const nevr_friends_platform::Picture picture = nevr_friends_platform::FindPicture(actor, element);
  Spot& spot = s.spots[element];
  const auto release = [&] {
    const int was = std::exchange(spot.texture, -1);
    if (was > 0 && !Held(was)) s.textures[static_cast<std::size_t>(was)].releasedMs = now;
  };
  if (picture.behaviour == nullptr || picture.generation != spot.generation) {  // a new canvas starts on its own texture
    release();
    spot.generation = picture.generation;
  }
  if (picture.behaviour == nullptr) return;
  Pixels pixels;
  if (player != 0) {
    std::lock_guard<std::mutex> lock(s.mutex);
    const auto it = s.byPlayer.find(player);
    if (it != s.byPlayer.end()) pixels = it->second;
  }
  const int texture = pixels != nullptr ? TextureFor(player, now) : 0;
  if (texture == spot.texture) return;
  release();
  Texture& t = s.textures[static_cast<std::size_t>(texture)];
  if (texture != 0 && !Held(texture)) {
    t.player = player;
    nevr_friends_platform::ServePicture(t.name, *pixels, "friends panel avatar " + std::to_string(texture));
  }
  spot.texture = texture;
  nevr_friends_platform::ApplyTexture(picture.behaviour, t.name);
}

}  // namespace

void ShowProfile(std::uint64_t rosterId) {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.profileWanted = rosterId;
}

void OnFrame() {
  if (!nevr_friends_platform::PicturesReady()) return;
  State& s = S();
  const std::uint64_t now = nevr_friends_platform::NowMs();
  if (now < s.nextCheckMs) return;
  s.nextCheckMs = now + kCheckMs;
  if (s.textures.empty()) {
    const nevr_friends_canvas::Pictures all = nevr_friends_canvas::StandardPictures();
    for (const auto& row : all.rows)
      for (const std::uint64_t name : row) s.textures.push_back({name, 0, 0});
    for (const std::uint64_t name : all.profile) s.textures.push_back({name, 0, 0});
  }
  const std::vector<nevr_menu_friends_pack::PictureSpot> spots = nevr_menu_friends_pack::Pictures();
  if (!s.working.load()) {
    std::vector<Wanted> wanted;
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      for (const auto& p : spots) {
        const auto retry = s.retryAt.find(p.player);
        if (p.player != 0 && !p.url.empty() && s.byPlayer.count(p.player) == 0 &&
            (retry == s.retryAt.end() || now >= retry->second))
          wanted.push_back({p.player, p.url});
      }
    }
    if (!wanted.empty()) {
      s.working = true;
      std::thread(Fetch, std::move(wanted)).detach();
    }
  }
  std::uint64_t profile = 0;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    profile = s.profileWanted;
  }
  for (const auto& p : spots) Show(kPanelActor, p.element, p.player, now);
  if (profile != 0) Show(kPopupActor, kProfileElement, profile, now);
}

}  // namespace nevr_menu_friends_avatars
