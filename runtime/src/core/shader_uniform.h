// core/shader_uniform.h: takes the needless "non-uniform" marks off a DXIL shader's resource lookups, for Radeon cards.
//
// The Christmas lobby map brings its own shaders, converted from the 2018 game's, and the converter marked every lookup
// NonUniformResourceIndex: about 91 in a pixel shader, where the game's own have at most 5. An AMD driver turns such a
// lookup into a loop over the different indices of a wave. Nearly all of them take the index from a constant buffer, so
// it is the same for the whole draw and the mark says nothing; the game's own shaders leave those unmarked. A mark
// whose index comes from anywhere else (the light and decal loops) stays.
//
// Works on the compiled shader (a DXBC container with LLVM 3.7 bitcode): it finds each dx.op.createHandle call, follows
// its index, points the call's last operand at the constant `false` in place, and signs the container again. Whatever
// it does not know leaves the shader as it was. Pure logic (tests/core/test_shader_uniform.cpp); core/gpu_lost_pc.cpp
// hands it the game's shaders.
//
// It also limits a light number. A shader lit by the irradiance volumes takes a volume's number from a record (at byte 60
// of 64; 116 of 120 in the 2018 game's) and, unless it is -1, reads that volume's light from the per-frame constants at 48 times the number. The game
// never checks the number, and a Radeon does not check the bounds of a root constant buffer: with a wrong number the read
// lands anywhere (a page fault: the snowball hang, 2026-12-25; its shaders are put right in core/shader_records.h). `number == -1` becomes `number > 63`: there are 64 volumes, and any other number is now "no volume" too.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace evr_gpu {

using Digest = std::array<std::uint8_t, 16>;

namespace shader_detail {

struct Unknown : std::runtime_error {
  using std::runtime_error::runtime_error;
};

inline std::uint32_t U32(const std::uint8_t* p) {
  return p[0] | std::uint32_t{p[1]} << 8 | std::uint32_t{p[2]} << 16 | std::uint32_t{p[3]} << 24;
}
inline void PutU32(std::uint8_t* p, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}

/// LLVM's bit reader.
class Bits {
 public:
  Bits(const std::uint8_t* data, std::size_t size) : data_(data), bits_(size * 8) {}
  std::size_t at() const { return at_; }
  std::size_t end() const { return bits_; }
  std::uint64_t Read(unsigned n) {
    if (n > 64 || n > bits_ - at_) throw Unknown("past the end");
    std::uint64_t v = 0;
    for (unsigned got = 0; got < n;) {
      const unsigned off = at_ & 7, take = std::min(8 - off, n - got);
      v |= static_cast<std::uint64_t>((data_[at_ >> 3] >> off) & ((1u << take) - 1)) << got;
      got += take;
      at_ += take;
    }
    return v;
  }
  std::uint64_t Vbr(unsigned n) {
    if (n < 2 || n > 32) throw Unknown("vbr width");
    std::uint64_t v = 0;
    for (unsigned shift = 0; shift < 64; shift += n - 1) {
      const std::uint64_t c = Read(n);
      v |= (c & ((std::uint64_t{1} << (n - 1)) - 1)) << shift;
      if ((c >> (n - 1)) == 0) return v;
    }
    throw Unknown("vbr length");
  }
  void Align32() { Skip((32 - at_ % 32) % 32); }
  void Skip(std::size_t n) {
    if (n > bits_ - at_) throw Unknown("past the end");
    at_ += n;
  }

 private:
  const std::uint8_t* data_;
  std::size_t bits_, at_ = 0;
};

struct Edit {
  std::size_t bit;       // in the bitcode
  unsigned width;        // of the operand as it is written (chunks of 6 bits)
  std::uint32_t value;   // what it becomes
};

/// Walks a DXIL module and collects the createHandle marks to take off.
class Marks {
 public:
  Marks(const std::uint8_t* bitcode, std::size_t size) : s_(bitcode, size) {
    if (s_.Read(32) != 0xdec04342u) throw Unknown("not bitcode");
    while (s_.end() - s_.at() >= 64 && s_.Read(2) == 1) EnterBlock(0);
  }
  const std::vector<Edit>& edits() const { return edits_; }
  /// Two for each light number that gets a limit.
  const std::vector<Edit>& limits() const { return limits_; }

 private:
  enum Block : unsigned { kBlockInfo = 0, kModule = 8, kConstants = 11, kFunction = 12, kTypes = 17 };
  enum class Kind : std::uint8_t { kOther, kConst, kFollow, kCall };
  struct Value {
    Kind kind = Kind::kOther;
    bool isBool = false;                // kConst: an i1
    bool known = false;                 // kConst: an integer, `number`
    std::int64_t number = 0;
    std::vector<std::uint32_t> from;    // kFollow: made of these; kCall: its arguments
  };
  struct Type {
    enum { kOther, kVoid, kBool, kFunction, kPointer } kind = kOther;
    std::uint32_t inner = 0;   // a function's return type, a pointer's target
    std::uint32_t params = 0;
  };
  struct AbbrevOp {
    enum { kLiteral, kFixed, kVbr, kArray, kChar6, kBlob } kind;
    std::uint64_t value;
  };
  using Abbrev = std::vector<AbbrevOp>;
  struct Operand {
    std::uint64_t v;
    std::size_t bit;
    unsigned width;   // 0: not a 6-bit VBR, cannot be rewritten
  };

  void EnterBlock(int depth) {
    if (depth > 16) throw Unknown("depth");
    const unsigned id = static_cast<unsigned>(s_.Vbr(8)), width = static_cast<unsigned>(s_.Vbr(4));
    s_.Align32();
    const std::size_t words = s_.Read(32);
    if (width < 2 || width > 32 || words > (s_.end() - s_.at()) / 32) throw Unknown("block");
    const std::size_t end = s_.at() + words * 32;
    if (id != kBlockInfo && id != kModule && id != kConstants && id != kFunction && id != kTypes) {
      s_.Skip(words * 32);   // names, metadata, attributes: no values
      return;
    }
    std::vector<Abbrev> abbrevs = id < info_.size() ? info_[id] : std::vector<Abbrev>{};
    std::size_t aboutBlock = ~std::size_t{0};
    const std::size_t outside = values_.size();
    if (id == kFunction) BeginFunction();
    std::vector<Operand> ops;
    for (;;) {
      if (s_.at() >= end) throw Unknown("block end");
      const std::uint64_t abbrev = s_.Read(width);
      if (abbrev == 0) {
        s_.Align32();
        break;
      }
      if (abbrev == 1) {
        EnterBlock(depth + 1);
        continue;
      }
      if (abbrev == 2) {
        Abbrev a = DefineAbbrev();
        if (id != kBlockInfo) abbrevs.push_back(std::move(a));
        else if (aboutBlock < info_.size()) info_[aboutBlock].push_back(std::move(a));
        continue;
      }
      ops.clear();
      if (abbrev == 3) {
        ops.push_back({s_.Vbr(6), 0, 0});
        for (std::uint64_t n = s_.Vbr(6); n > 0; --n) ops.push_back(ReadVbr(6));
      } else {
        if (abbrev - 4 >= abbrevs.size()) throw Unknown("abbreviation");
        ReadAbbreviated(abbrevs[abbrev - 4], ops);
      }
      if (ops.empty()) throw Unknown("record");
      if (id == kBlockInfo) {
        if (ops[0].v == 1) aboutBlock = static_cast<std::size_t>(Op(ops, 1));
      } else {
        Record(id, ops);
      }
    }
    if (s_.at() != end) throw Unknown("block length");
    if (id == kFunction) values_.resize(outside);
  }

  Operand ReadVbr(unsigned n) {
    const std::size_t from = s_.at();
    const std::uint64_t v = s_.Vbr(n);
    return {v, from, n == 6 ? static_cast<unsigned>(s_.at() - from) : 0};
  }

  Abbrev DefineAbbrev() {
    Abbrev a;
    for (std::uint64_t n = s_.Vbr(5); n > 0; --n) {
      if (s_.Read(1) != 0) {
        a.push_back({AbbrevOp::kLiteral, s_.Vbr(8)});
        continue;
      }
      switch (s_.Read(3)) {
        case 1: a.push_back({AbbrevOp::kFixed, s_.Vbr(5)}); break;
        case 2: a.push_back({AbbrevOp::kVbr, s_.Vbr(5)}); break;
        case 3: a.push_back({AbbrevOp::kArray, 0}); break;
        case 4: a.push_back({AbbrevOp::kChar6, 0}); break;
        case 5: a.push_back({AbbrevOp::kBlob, 0}); break;
        default: throw Unknown("abbreviation operand");
      }
    }
    return a;
  }

  Operand ReadScalar(const AbbrevOp& o) {
    switch (o.kind) {
      case AbbrevOp::kLiteral: return {o.value, 0, 0};
      case AbbrevOp::kFixed: return {o.value != 0 ? s_.Read(static_cast<unsigned>(std::min<std::uint64_t>(o.value, 65))) : 0, 0, 0};
      case AbbrevOp::kVbr: return o.value != 0 ? ReadVbr(static_cast<unsigned>(std::min<std::uint64_t>(o.value, 33))) : Operand{0, 0, 0};
      case AbbrevOp::kChar6: return {s_.Read(6), 0, 0};
      default: throw Unknown("abbreviation scalar");
    }
  }

  void ReadAbbreviated(const Abbrev& a, std::vector<Operand>& ops) {
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (a[i].kind == AbbrevOp::kArray) {
        if (i + 1 >= a.size()) throw Unknown("array");
        for (std::uint64_t n = s_.Vbr(6); n > 0; --n) {
          if (s_.at() >= s_.end()) throw Unknown("array");
          ops.push_back(ReadScalar(a[i + 1]));
        }
        ++i;
      } else if (a[i].kind == AbbrevOp::kBlob) {
        const std::uint64_t n = s_.Vbr(6);
        s_.Align32();
        if (n > s_.end() / 8) throw Unknown("blob");
        s_.Skip(static_cast<std::size_t>(n) * 8);
        s_.Align32();
      } else {
        ops.push_back(ReadScalar(a[i]));
      }
    }
  }

  static std::uint64_t Op(const std::vector<Operand>& ops, std::size_t i) {
    if (i >= ops.size()) throw Unknown("operand");
    return ops[i].v;
  }

  const Type& TypeAt(std::uint64_t i) const {
    if (i >= types_.size()) throw Unknown("type");
    return types_[static_cast<std::size_t>(i)];
  }

  /// A function type, given directly or as a pointer to it.
  const Type& FunctionType(std::uint64_t i) const {
    const Type& t = TypeAt(i);
    const Type& f = t.kind == Type::kPointer ? TypeAt(t.inner) : t;
    if (f.kind != Type::kFunction) throw Unknown("function type");
    return f;
  }

  void Record(unsigned block, const std::vector<Operand>& ops) {
    const std::uint64_t code = ops[0].v;
    if (block == kTypes) {
      if (code == 1 || code == 19) return;   // the count, a struct's name
      Type t;
      if (code == 2) t.kind = Type::kVoid;
      if (code == 7 && Op(ops, 1) == 1) t.kind = Type::kBool;
      if (code == 8) t = {Type::kPointer, static_cast<std::uint32_t>(Op(ops, 1)), 0};
      if (code == 21) t = {Type::kFunction, static_cast<std::uint32_t>(Op(ops, 2)), static_cast<std::uint32_t>(ops.size() - 3)};
      types_.push_back(t);
    } else if (block == kModule) {
      if (code == 7 || code == 9 || code == 14) values_.emplace_back();   // a global variable, an alias
      if (code == 8) {
        values_.emplace_back();
        if (Op(ops, 3) == 0) bodies_.push_back(FunctionType(Op(ops, 1)).params);
      }
    } else if (block == kConstants) {
      if (code == 1) {
        constIsBool_ = TypeAt(Op(ops, 1)).kind == Type::kBool;
        return;
      }
      Value v;
      v.kind = Kind::kConst;
      v.isBool = constIsBool_;
      if (code == 2) v.known = true;   // null: 0
      if (code == 4) {
        const std::uint64_t raw = Op(ops, 1);
        v.known = true;
        v.number = (raw & 1) != 0 ? -static_cast<std::int64_t>(raw >> 1) : static_cast<std::int64_t>(raw >> 1);
      }
      values_.push_back(std::move(v));
    } else if (block == kFunction) {
      Instruction(static_cast<unsigned>(code), ops);
    }
  }

  void BeginFunction() {
    if (nextBody_ >= bodies_.size()) throw Unknown("function body");
    const std::uint32_t params = bodies_[nextBody_++];
    if (params > 256) throw Unknown("parameters");
    values_.resize(values_.size() + params);
  }

  /// Operand `i` as a value: it is written as how many values back.
  std::uint32_t Ref(const std::vector<Operand>& ops, std::size_t i) const {
    return static_cast<std::uint32_t>(values_.size()) - static_cast<std::uint32_t>(Op(ops, i));
  }

  void Push(Kind kind, std::vector<std::uint32_t> from) {
    Value v;
    v.kind = kind;
    v.from = std::move(from);
    values_.push_back(std::move(v));
  }

  void Instruction(unsigned code, const std::vector<Operand>& ops) {
    switch (code) {
      case 1: case 10: case 11: case 12: case 15: case 33: case 35: case 36: case 44: case 45:
        return;   // block count, ret, br, switch, unreachable, debug locations, fence, stores: no value
      case 28:
        Compare(ops);
        return Push(Kind::kOther, {});
      case 2:     // a binary operator, a cast, an extractvalue
        if (ops.size() >= 4 && ops[3].v == kMul) Multiply(Ref(ops, 1), Ref(ops, 2));
        // An operand from further on is followed by its type; such a number is never found, so nothing is taken off.
        return Push(Kind::kFollow, {Ref(ops, 1), Ref(ops, 2)});
      case 3: case 26:
        return Push(Kind::kFollow, {Ref(ops, 1)});
      case 9: case 16: case 19: case 20: case 27: case 29: case 38: case 43: case 46: case 59:
        return Push(Kind::kOther, {});   // cmp, phi, alloca, load, insertvalue, select, getelementptr, atomics
      case 34:
        return Call(ops);
      default:
        throw Unknown("instruction");
    }
  }

  void Call(const std::vector<Operand>& ops) {
    const std::uint64_t cc = Op(ops, 2);
    if (((cc >> 15) & 1) == 0) throw Unknown("call without its type");
    std::size_t i = ((cc >> 17) & 1) != 0 ? 4 : 3;   // fast-math flags
    const Type& f = FunctionType(Op(ops, i++));
    ++i;                                             // the function
    if (ops.size() - std::min(i, ops.size()) != f.params) throw Unknown("call operands");
    std::vector<std::uint32_t> args;
    for (std::size_t k = i; k < ops.size(); ++k) args.push_back(Ref(ops, k));
    if (IsOp(args, kCreateHandle) && args.size() == 5) Handle(args, ops.back());
    if (TypeAt(f.inner).kind != Type::kVoid) Push(Kind::kCall, std::move(args));
  }

  static constexpr std::int64_t kCreateHandle = 57, kCbufferLoadLegacy = 59, kBufferLoad = 68;   // DXIL.rst, "Operations"
  static constexpr std::int64_t kLastVolume = 63;
  static constexpr std::uint32_t kMul = 2, kEqual = 32, kGreaterUnsigned = 34;   // LLVM's operator and predicates

  bool IsOp(const std::vector<std::uint32_t>& args, std::int64_t op) const {
    if (args.empty() || args[0] >= values_.size()) return false;
    const Value& v = values_[args[0]];
    return v.kind == Kind::kConst && v.known && !v.isBool && v.number == op;
  }

  bool IsNumber(std::uint32_t id, std::int64_t number) const {
    if (id >= values_.size()) return false;
    const Value& v = values_[id];
    return v.kind == Kind::kConst && v.known && !v.isBool && v.number == number;
  }

  /// Whether a value is the volume number of an irradiance record: bufferLoad(68, buffer, record, 60 or 116).
  bool IsVolumeNumber(std::uint32_t id) const {
    if (id >= values_.size() || values_[id].kind != Kind::kFollow || values_[id].from.size() != 1) return false;
    const std::uint32_t load = values_[id].from[0];
    if (load >= values_.size() || values_[load].kind != Kind::kCall) return false;
    const std::vector<std::uint32_t>& args = values_[load].from;
    return args.size() == 4 && IsOp(args, kBufferLoad) && (IsNumber(args[3], 60) || IsNumber(args[3], 116));
  }

  /// `number == -1`: kept until the number is seen to be used as an index.
  void Compare(const std::vector<Operand>& ops) {
    if (ops.size() != 4 || ops[3].v != kEqual || !IsNumber(Ref(ops, 2), -1) || !IsVolumeNumber(Ref(ops, 1))) return;
    // The limit: 63, or the nearest constant above it that the shader has. 65535 is still only 3 MB on, which the spare
    // memory after the constants covers (core/gpu_memory.h).
    std::uint32_t limit = 0;
    for (std::uint32_t no = 0; no < values_.size(); ++no) {
      const Value& v = values_[no];
      if (v.kind != Kind::kConst || v.isBool || !v.known || v.number < kLastVolume || v.number > 65535) continue;
      if (limit == 0 || v.number < values_[limit].number) limit = no;
    }
    const std::uint32_t back = static_cast<std::uint32_t>(values_.size()) - limit;
    if (limit == 0 || !Fits(ops[2], back) || !Fits(ops[3], kGreaterUnsigned)) return;
    compares_.push_back({Ref(ops, 1), {ops[2].bit, ops[2].width, back}, {ops[3].bit, ops[3].width, kGreaterUnsigned}});
  }

  /// `number * 3`: where its light is in the table.
  void Multiply(std::uint32_t a, std::uint32_t b) {
    if (!IsNumber(b, 3)) return;
    for (std::size_t i = 0; i < compares_.size(); ++i) {
      if (compares_[i].number != a) continue;
      limits_.push_back(compares_[i].limit);
      limits_.push_back(compares_[i].test);
      compares_.erase(compares_.begin() + static_cast<std::ptrdiff_t>(i));
      return;
    }
  }

  static bool Fits(const Operand& o, std::uint32_t value) {
    const unsigned payload = o.width / 6 * 5;
    return o.width != 0 && (payload >= 32 || value >> payload == 0);
  }

  /// createHandle(57, class, range, index, nonUniform).
  void Handle(const std::vector<std::uint32_t>& args, const Operand& mark) {
    if (args[4] >= values_.size() || !values_[args[4]].isBool || !values_[args[4]].known || values_[args[4]].number == 0) return;
    if (!SameForTheDraw(args[3], 0)) return;
    for (std::size_t no = 0; no < values_.size(); ++no) {
      const Value& v = values_[no];
      if (v.kind != Kind::kConst || !v.isBool || !v.known || v.number != 0) continue;
      const std::uint32_t back = static_cast<std::uint32_t>(values_.size() - no);
      if (Fits(mark, back)) edits_.push_back({mark.bit, mark.width, back});
      return;
    }
  }

  /// Whether a value is made of constants and constant buffer contents only.
  bool SameForTheDraw(std::uint32_t id, int depth) const {
    if (id >= values_.size() || depth > 32) return false;
    const Value& v = values_[id];
    std::size_t first = 0;
    if (v.kind == Kind::kConst) return true;
    if (v.kind == Kind::kCall) {
      if (!IsOp(v.from, kCbufferLoadLegacy) && !IsOp(v.from, kCreateHandle)) return false;
      first = 1;
    } else if (v.kind != Kind::kFollow) {
      return false;
    }
    for (std::size_t i = first; i < v.from.size(); ++i)
      if (!SameForTheDraw(v.from[i], depth + 1)) return false;
    return true;
  }

  Bits s_;
  std::array<std::vector<Abbrev>, 32> info_;
  std::vector<Type> types_;
  std::vector<Value> values_;
  std::vector<std::uint32_t> bodies_;
  std::size_t nextBody_ = 0;
  bool constIsBool_ = false;
  std::vector<Edit> edits_, limits_;
  struct LightTest {
    std::uint32_t number;   // the value compared
    Edit limit, test;
  };
  std::vector<LightTest> compares_;
};

}  // namespace shader_detail

/// The signature D3D12 checks in a DXBC container: MD5 of everything after it, with a last block of its own.
inline Digest ContainerDigest(const std::uint8_t* data, std::size_t size) {
  static const std::array<std::uint32_t, 64> k = [] {
    std::array<std::uint32_t, 64> t{};
    for (int i = 0; i < 64; ++i) t[i] = static_cast<std::uint32_t>(std::floor(std::fabs(std::sin(i + 1.0)) * 4294967296.0));
    return t;
  }();
  static constexpr unsigned kTurn[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
  std::uint32_t st[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
  const auto block = [&](const std::uint8_t* p) {
    std::uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    for (unsigned i = 0; i < 64; ++i) {
      std::uint32_t f = 0;
      unsigned g = 0;
      switch (i / 16) {
        case 0: f = (b & c) | (~b & d); g = i; break;
        case 1: f = (d & b) | (~d & c); g = (5 * i + 1) % 16; break;
        case 2: f = b ^ c ^ d; g = (3 * i + 5) % 16; break;
        default: f = c ^ (b | ~d); g = (7 * i) % 16; break;
      }
      f += a + k[i] + shader_detail::U32(p + 4 * g);
      const unsigned turn = kTurn[i / 16][i % 4];
      a = d;
      d = c;
      c = b;
      b += f << turn | f >> (32 - turn);
    }
    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
  };
  const std::size_t whole = size / 64 * 64, rest = size - whole;
  for (std::size_t i = 0; i < whole; i += 64) block(data + i);
  const std::uint32_t bits = static_cast<std::uint32_t>(size * 8), last = static_cast<std::uint32_t>(size * 2) | 1;
  std::uint8_t tail[64] = {};
  if (rest >= 56) {
    std::memcpy(tail, data + whole, rest);
    tail[rest] = 0x80;
    block(tail);
    std::memset(tail, 0, sizeof tail);
    shader_detail::PutU32(tail, bits);
  } else {
    shader_detail::PutU32(tail, bits);
    if (rest != 0) std::memcpy(tail + 4, data + whole, rest);
    tail[4 + rest] = 0x80;
  }
  shader_detail::PutU32(tail + 60, last);
  block(tail);
  Digest out{};
  for (int i = 0; i < 4; ++i) shader_detail::PutU32(out.data() + 4 * i, st[i]);
  return out;
}

/// `shader` (a DXBC container) with the needless marks taken off, `marks` of them, and `limits` light numbers limited;
/// empty when there is nothing to change or anything in it is not as expected.
inline std::vector<std::uint8_t> WithoutNeedlessNonUniform(const void* shader, std::size_t size, int* marks = nullptr,
                                                           int* limits = nullptr) {
  using namespace shader_detail;
  if (marks != nullptr) *marks = 0;
  if (limits != nullptr) *limits = 0;
  const auto* p = static_cast<const std::uint8_t*>(shader);
  if (p == nullptr || size < 36 || size > (64u << 20) || std::memcmp(p, "DXBC", 4) != 0 || U32(p + 24) != size) return {};
  const std::uint32_t parts = U32(p + 28);
  if (parts > (size - 32) / 4) return {};
  std::size_t from = 0, length = 0;
  for (std::uint32_t i = 0; i < parts; ++i) {
    const std::size_t at = U32(p + 32 + 4 * i);
    if (at > size || size - at < 32 || std::memcmp(p + at, "DXIL", 4) != 0) continue;
    const std::size_t offset = U32(p + at + 24);   // the program header: ..., "DXIL", version, bitcode offset and size
    from = at + 16 + offset;
    length = U32(p + at + 28);
    if (offset > size || from > size || length > size - from) return {};
  }
  if (length < 8) return {};
  std::vector<Edit> edits;
  int taken = 0, limited = 0;
  try {
    const Marks found(p + from, length);
    edits = found.edits();
    taken = static_cast<int>(edits.size());
    limited = static_cast<int>(found.limits().size() / 2);
    edits.insert(edits.end(), found.limits().begin(), found.limits().end());
  } catch (const Unknown&) {
    return {};
  }
  if (edits.empty() || std::memcmp(ContainerDigest(p + 20, size - 20).data(), p + 4, 16) != 0) return {};
  std::vector<std::uint8_t> out(p, p + size);
  for (const Edit& e : edits) {
    const unsigned chunks = e.width / 6;
    for (unsigned c = 0; c < chunks; ++c) {
      const std::uint32_t six = (c * 5 < 32 ? e.value >> (c * 5) & 31 : 0) | (c + 1 < chunks ? 32u : 0u);
      for (unsigned b = 0; b < 6; ++b) {
        const std::size_t bit = from * 8 + e.bit + c * 6 + b;
        const auto mask = static_cast<std::uint8_t>(1u << (bit & 7));
        out[bit >> 3] = static_cast<std::uint8_t>((six >> b & 1) != 0 ? out[bit >> 3] | mask : out[bit >> 3] & ~mask);
      }
    }
  }
  const Digest d = ContainerDigest(out.data() + 20, size - 20);
  std::memcpy(out.data() + 4, d.data(), d.size());
  if (marks != nullptr) *marks = taken;
  if (limits != nullptr) *limits = limited;
  return out;
}

}  // namespace evr_gpu
