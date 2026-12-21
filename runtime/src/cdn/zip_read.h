// cdn/zip_read.h: reads members of a zip file (stored or deflated, no zip64, no encryption). Every member's size and
// CRC are checked. Shared by PC and Quest; no exceptions escape but std::bad_alloc.
#pragma once

#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace evr_cdn {

struct ZipMember {
  std::string name;
  std::uint32_t method = 0, crc = 0, packed = 0, size = 0, offset = 0;
};

class ZipFile {
 public:
  explicit ZipFile(const std::string& path) : f_(std::fopen(path.c_str(), "rb")) { ok_ = f_ != nullptr && ReadDirectory(); }
  ~ZipFile() {
    if (f_ != nullptr) std::fclose(f_);
  }
  ZipFile(const ZipFile&) = delete;
  ZipFile& operator=(const ZipFile&) = delete;

  bool ok() const { return ok_; }
  const std::vector<ZipMember>& members() const { return members_; }
  const ZipMember* Find(const std::string& name) const {
    for (const ZipMember& m : members_)
      if (m.name == name) return &m;
    return nullptr;
  }

  /// Hands the member's bytes to `sink` in pieces; false on a damaged member or when the sink says stop.
  bool Read(const ZipMember& m, const std::function<bool(const void*, std::size_t)>& sink) {
    std::uint8_t local[30];
    if (!At(m.offset, local, sizeof local) || U32(local) != 0x04034b50) return false;
    if (!Seek(std::uint64_t{m.offset} + sizeof local + U16(local + 26) + U16(local + 28))) return false;
    std::vector<std::uint8_t> in(1 << 18), out(1 << 18);
    std::uint64_t left = m.packed, made = 0;
    uLong crc = crc32(0, nullptr, 0);
    const auto emit = [&](const std::uint8_t* p, std::size_t n) {
      made += n;
      crc = crc32(crc, p, static_cast<uInt>(n));
      return made <= m.size && sink(p, n);
    };
    if (m.method == 0) {
      while (left > 0) {
        const std::size_t n = left < in.size() ? static_cast<std::size_t>(left) : in.size();
        if (std::fread(in.data(), 1, n, f_) != n || !emit(in.data(), n)) return false;
        left -= n;
      }
      return made == m.size && crc == m.crc;
    }
    if (m.method != 8) return false;
    z_stream z{};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return false;
    int r = Z_OK;
    bool good = true;
    while (good && r != Z_STREAM_END) {
      if (z.avail_in == 0) {
        const std::size_t n = left < in.size() ? static_cast<std::size_t>(left) : in.size();
        if (n == 0 || std::fread(in.data(), 1, n, f_) != n) break;
        left -= n;
        z.next_in = in.data();
        z.avail_in = static_cast<uInt>(n);
      }
      z.next_out = out.data();
      z.avail_out = static_cast<uInt>(out.size());
      r = inflate(&z, Z_NO_FLUSH);
      if (r != Z_OK && r != Z_STREAM_END) break;
      const std::size_t n = out.size() - z.avail_out;
      if (n > 0) good = emit(out.data(), n);
    }
    inflateEnd(&z);
    return good && r == Z_STREAM_END && made == m.size && crc == m.crc;
  }

  bool ReadAll(const ZipMember& m, std::string* out) {
    out->clear();
    return Read(m, [&](const void* p, std::size_t n) {
      out->append(static_cast<const char*>(p), n);
      return true;
    });
  }

 private:
  static std::uint32_t U16(const std::uint8_t* p) { return p[0] | p[1] << 8; }
  static std::uint32_t U32(const std::uint8_t* p) { return U16(p) | U16(p + 2) << 16; }
#ifdef _WIN32
  bool Seek(std::uint64_t at) { return _fseeki64(f_, static_cast<long long>(at), SEEK_SET) == 0; }
  std::uint64_t Size() { return _fseeki64(f_, 0, SEEK_END) == 0 ? static_cast<std::uint64_t>(_ftelli64(f_)) : 0; }
#else
  bool Seek(std::uint64_t at) { return fseeko(f_, static_cast<off_t>(at), SEEK_SET) == 0; }
  std::uint64_t Size() { return fseeko(f_, 0, SEEK_END) == 0 ? static_cast<std::uint64_t>(ftello(f_)) : 0; }
#endif
  bool At(std::uint64_t at, void* out, std::size_t n) { return Seek(at) && std::fread(out, 1, n, f_) == n; }

  bool ReadDirectory() {
    const std::uint64_t size = Size();
    if (size < 22) return false;
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(size < 65557 ? size : 65557));
    if (!At(size - tail.size(), tail.data(), tail.size())) return false;
    std::size_t e = tail.size() - 22;
    while (U32(&tail[e]) != 0x06054b50) {
      if (e == 0) return false;
      --e;
    }
    const std::uint32_t count = U16(&tail[e + 10]), bytes = U32(&tail[e + 12]), at = U32(&tail[e + 16]);
    if (count == 0xffff || at == 0xffffffff || std::uint64_t{at} + bytes > size) return false;  // zip64 or damaged
    std::vector<std::uint8_t> dir(bytes);
    if (bytes == 0 || !At(at, dir.data(), dir.size())) return false;
    std::size_t p = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
      if (dir.size() - p < 46 || U32(&dir[p]) != 0x02014b50) return false;
      const std::size_t name = U16(&dir[p + 28]), all = 46 + name + U16(&dir[p + 30]) + U16(&dir[p + 32]);
      if (dir.size() - p < all || (U16(&dir[p + 8]) & 1) != 0) return false;
      ZipMember m;
      m.method = U16(&dir[p + 10]);
      m.crc = U32(&dir[p + 16]);
      m.packed = U32(&dir[p + 20]);
      m.size = U32(&dir[p + 24]);
      m.offset = U32(&dir[p + 42]);
      m.name.assign(reinterpret_cast<const char*>(&dir[p + 46]), name);
      if (m.name.empty() || m.name.back() != '/') members_.push_back(std::move(m));
      p += all;
    }
    return true;
  }

  std::FILE* f_;
  bool ok_ = false;
  std::vector<ZipMember> members_;
};

/// The level a .kfclvl replaces ("mpl_lobby_b2"): the map loader wants the file to carry that name. Empty: not a map.
inline std::string MapNameFromManifest(const std::string& manifest) {
  const nlohmann::json j = nlohmann::json::parse(manifest, nullptr, false);
  if (!j.is_object() || !j.contains("name") || !j["name"].is_string() || !j.contains("level_hash")) return {};
  const std::string name = j["name"].get<std::string>();
  if (name.empty() || name.size() > 64) return {};
  for (char c : name)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return {};
  return name;
}

}  // namespace evr_cdn
