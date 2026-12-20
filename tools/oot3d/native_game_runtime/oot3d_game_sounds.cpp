#include "oot3d_game_sounds.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#if !defined(_WIN32)
#include <cerrno>
#include <charconv>
#include <sys/stat.h>
#include <unistd.h>
#endif

// NW4C / CTR sound archive (CSAR) reader and a small renderer for its sequence sounds.
// Layout notes (all little endian except the sequence byte code, which is big endian):
//   CSAR: sections STRG 0x2000, INFO 0x2001, FILE 0x2002. INFO body: 8 references to tables
//     (sound 0x2100, bank 0x2101, wave archive 0x2103, file 0x2106, ...); a table is a u32 count
//     and {u16 type, u16, s32 offset} references relative to the table.
//   Sound info 0x2200: u32 file id, u32 player id, u8 volume, reference to the detail
//     (0x2203 sequence: reference to a bank item id table, u32 track flags, u32 option flags,
//     option bit 0 = start offset in the sequence data).
//   File info 0x220A: reference 0x220C internal location -> sized reference to the FILE body.
//   CSEQ: DATA 0x5000 holds the byte code; offsets are relative to the DATA body.
//   CBNK: INFO 0x5800: reference to the wave id table {war item id, wave index}, reference to
//     the instrument table. Instrument 0x5900 -> key region chunk -> key region 0x5901 ->
//     velocity chunk -> velocity region 0x5902 (u32 wave id table index, u32 option flags and a
//     u32 per set bit: 0 original key, 1 volume, 2 pan, 3 pitch f32, 4 note-off/key group,
//     9 offset of a reference to the ADSHR curve). Chunks: 0x6000 direct, 0x6001 range
//     (u32 count, u8 upper keys padded to 4, references), 0x6002 index (u8 min, u8 max).
//   CWAR: INFO 0x6800 lists sized references to the CWAVs relative to the DATA 0x6801 body.
//   CWAV: INFO 0x7000: u8 encoding (0 PCM8, 1 PCM16, 2 DSP-ADPCM), u8 loop, u32 rate,
//     u32 loop start, u32 loop end (= frame count), u32, channel reference table
//     (0x7100: sample reference relative to the DATA 0x7001 body, ADPCM info reference).

namespace Oot3dNativeGame {
namespace {
using Bytes = std::vector<uint8_t>;

[[noreturn]] void Fail(const char *what) { throw std::runtime_error(what); }

size_t Need(const Bytes &b, uint64_t p, uint64_t n) {
  if (p > b.size() || n > b.size() - p)
    Fail("Truncated sound data");
  return static_cast<size_t>(p);
}
uint8_t U8(const Bytes &b, uint64_t p) { return b[Need(b, p, 1)]; }
uint16_t U16(const Bytes &b, uint64_t p) {
  const auto i = Need(b, p, 2);
  return static_cast<uint16_t>(b[i] | b[i + 1] << 8);
}
uint32_t U32(const Bytes &b, uint64_t p) {
  const auto i = Need(b, p, 4);
  return uint32_t(b[i]) | uint32_t(b[i + 1]) << 8 | uint32_t(b[i + 2]) << 16 |
         uint32_t(b[i + 3]) << 24;
}
int32_t S32(const Bytes &b, uint64_t p) { return static_cast<int32_t>(U32(b, p)); }
int16_t S16(const Bytes &b, uint64_t p) { return static_cast<int16_t>(U16(b, p)); }
float F32(const Bytes &b, uint64_t p) {
  const uint32_t v = U32(b, p);
  float f;
  std::memcpy(&f, &v, sizeof f);
  return f;
}
uint64_t U64(const Bytes &b, uint64_t p) { return U32(b, p) | uint64_t(U32(b, p + 4)) << 32; }
uint32_t Magic(const char (&m)[5]) {
  return uint32_t(uint8_t(m[0])) | uint32_t(uint8_t(m[1])) << 8 |
         uint32_t(uint8_t(m[2])) << 16 | uint32_t(uint8_t(m[3])) << 24;
}

// base + signed offset, refusing to leave [0, limit].
uint64_t Rel(uint64_t base, int64_t offset, uint64_t limit) {
  if (offset < 0 ? uint64_t(-offset) > base : uint64_t(offset) > limit - std::min(limit, base))
    Fail("Sound reference outside data");
  const uint64_t at = base + offset;
  if (at > limit)
    Fail("Sound reference outside data");
  return at;
}
// Reference {u16 type, u16, s32 offset} at `at`, relative to `base`; nullopt for a null one
// (offset -1) or a type mismatch (`type` 0 accepts any).
std::optional<uint64_t> Ref(const Bytes &b, uint64_t at, uint64_t base, uint16_t type = 0,
                            uint16_t *found = nullptr) {
  const auto t = U16(b, at);
  const auto o = S32(b, at + 4);
  if (found)
    *found = t;
  if (o == -1 || (type && t != type))
    return std::nullopt;
  return Rel(base, o, b.size());
}

// ---------------------------------------------------------------------------------------------
// RomFS level 3 (as in oot3d_game_language.cpp).
struct RomFsFile {
  std::string Parent;
  std::string Name;
  uint64_t Payload; // relative to the image
  uint64_t Length;
};

std::string Utf16Name(const Bytes &b, size_t p, size_t n) {
  if (n % 2)
    Fail("Invalid RomFS name extent");
  Need(b, p, n);
  std::string result;
  for (size_t i = 0; i < n; i += 2) {
    if (b[p + i + 1] || b[p + i] > 127)
      return {};
    result += char(b[p + i]);
  }
  return result;
}

class RomFsImage {
public:
  RomFsImage(const std::filesystem::path &path, uint64_t offset, uint64_t size)
      : mDescriptor(InheritedDescriptor(path)), mOffset(offset), mSize(size) {
    if (mDescriptor < 0) {
      mStream.open(path, std::ios::binary);
      if (!mStream)
        Fail("Cannot open RomFS");
    }
    const auto fileSize = FileSize(path);
    if (mOffset > fileSize)
      Fail("RomFS offset outside file");
    if (!mSize)
      mSize = fileSize - mOffset;
    if (mSize > fileSize - mOffset)
      Fail("RomFS size outside file");
    const auto magic = Read(0, 4);
    const uint64_t base = U32(magic, 0) == 0x43465649U ? 0x1000 : 0;
    const auto header = Read(base, 40);
    if (U32(header, 0) != 40)
      Fail("Invalid RomFS Level-3 header");
    const auto dirs = Read(base + U32(header, 12), U32(header, 16));
    const auto files = Read(base + U32(header, 28), U32(header, 32));
    const uint64_t data = base + U32(header, 36);
    std::vector<std::pair<uint32_t, std::string>> directory;
    for (size_t p = 0; p < dirs.size();) {
      const auto n = U32(dirs, p + 20);
      directory.emplace_back(static_cast<uint32_t>(p), Utf16Name(dirs, p + 24, n));
      p += (24ULL + n + 3) & ~size_t(3);
    }
    for (size_t p = 0; p < files.size();) {
      const auto n = U32(files, p + 28);
      RomFsFile file{{}, Utf16Name(files, p + 32, n), U64(files, p + 8), U64(files, p + 16)};
      if (data <= mSize && file.Payload <= mSize - data &&
          file.Length <= mSize - data - file.Payload) {
        file.Payload += data;
        const auto parent = U32(files, p);
        for (const auto &[at, name] : directory)
          if (at == parent)
            file.Parent = name;
        mFiles.push_back(std::move(file));
      }
      p += (32ULL + n + 3) & ~size_t(3);
    }
  }
  Bytes Read(uint64_t at, uint64_t count) {
    if (at > mSize || count > mSize - at || count > 64 * 1024 * 1024)
      Fail("RomFS read outside image");
    Bytes result(static_cast<size_t>(count));
    if (result.empty())
      return result;
#if !defined(_WIN32)
    if (mDescriptor >= 0) {
      for (size_t done = 0; done < result.size();) {
        const auto read = ::pread(mDescriptor, result.data() + done, result.size() - done,
                                  static_cast<off_t>(mOffset + at + done));
        if (read < 0 && errno == EINTR)
          continue;
        if (read <= 0)
          Fail("Cannot read RomFS");
        done += static_cast<size_t>(read);
      }
      return result;
    }
#endif
    mStream.clear();
    mStream.seekg(static_cast<std::streamoff>(mOffset + at));
    if (!mStream.read(reinterpret_cast<char *>(result.data()),
                      static_cast<std::streamsize>(result.size())))
      Fail("Cannot read RomFS");
    return result;
  }
  const std::vector<RomFsFile> &Files() const { return mFiles; }

private:
  // A descriptor handed over as /proc/self/fd/N (Android document picker): read through it.
  static int InheritedDescriptor(const std::filesystem::path &path) {
#if !defined(_WIN32)
    constexpr std::string_view prefix = "/proc/self/fd/";
    const auto text = path.string();
    if (!std::string_view(text).starts_with(prefix))
      return -1;
    int descriptor = -1;
    const auto *first = text.data() + prefix.size();
    const auto *last = text.data() + text.size();
    const auto parsed = std::from_chars(first, last, descriptor);
    if (parsed.ec != std::errc{} || parsed.ptr != last || descriptor < 0)
      return -1;
    struct stat status {};
    return ::fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) ? descriptor : -1;
#else
    (void)path;
    return -1;
#endif
  }
  uint64_t FileSize(const std::filesystem::path &path) const {
#if !defined(_WIN32)
    if (mDescriptor >= 0) {
      struct stat status {};
      if (::fstat(mDescriptor, &status) != 0)
        Fail("Cannot read RomFS");
      return static_cast<uint64_t>(status.st_size);
    }
#endif
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error)
      Fail("Cannot size RomFS");
    return size;
  }

  int mDescriptor = -1; // borrowed, never closed here
  std::ifstream mStream;
  uint64_t mOffset, mSize;
  std::vector<RomFsFile> mFiles;
};

// ---------------------------------------------------------------------------------------------
// Sections of an NW4C file: {u16 type, u16, u32 offset, u32 size} from 0x14, count u16 at 0x10.
struct Section {
  uint64_t Offset = 0, Size = 0;
  bool Found = false;
};
// `header` may be just the start of a file of `fileSize` bytes (0 = header is the whole file).
Section FindSection(const Bytes &header, uint16_t type, uint64_t fileSize = 0) {
  if (!fileSize)
    fileSize = header.size();
  const auto count = U16(header, 0x10);
  for (uint32_t i = 0; i < count && i < 16; ++i) {
    const uint64_t at = 0x14 + i * 12ULL;
    if (U16(header, at) != type)
      continue;
    Section s{U32(header, at + 4), U32(header, at + 8), true};
    if (s.Offset > fileSize || s.Size > fileSize - s.Offset || s.Size < 8)
      Fail("Sound section outside file");
    return s;
  }
  return {};
}

struct Adshr {
  int Attack = 127, Decay = 127, Sustain = 127, Hold = 0, Release = 127;
};
struct Region {
  uint32_t WaveIndex = 0; // into the bank's wave id table
  int OriginalKey = 60;
  int Volume = 127;
  int Pan = 64;
  float Pitch = 1.0f;
  Adshr Envelope;
};
using Wave = GameWave;

void DecodeDspAdpcm(const Bytes &b, uint64_t at, uint32_t frames, const std::array<int16_t, 16> &c,
                    std::vector<float> &out, float weight) {
  int32_t h1 = 0, h2 = 0;
  for (uint32_t i = 0; i < frames; i += 14) {
    const uint64_t frame = at + uint64_t(i / 14) * 8;
    const uint8_t header = U8(b, frame);
    const int scale = 1 << (header & 0xF);
    const int predictor = (header >> 4) & 7;
    const int32_t c1 = c[predictor * 2], c2 = c[predictor * 2 + 1];
    for (uint32_t n = 0; n < 14 && i + n < frames; ++n) {
      const uint8_t byte = U8(b, frame + 1 + n / 2);
      int nibble = n % 2 ? byte & 0xF : byte >> 4;
      if (nibble >= 8)
        nibble -= 16;
      int32_t s = ((nibble * scale) << 11) + 1024 + c1 * h1 + c2 * h2;
      s >>= 11;
      s = std::clamp(s, -32768, 32767);
      h2 = h1;
      h1 = s;
      out[i + n] += float(s) / 32768.0f * weight;
    }
  }
}

Wave DecodeCwav(const Bytes &cwav) {
  if (U32(cwav, 0) != Magic("CWAV"))
    Fail("Not a CWAV");
  const auto info = FindSection(cwav, 0x7000);
  const auto data = FindSection(cwav, 0x7001);
  if (!info.Found || !data.Found)
    Fail("CWAV sections missing");
  const uint64_t body = info.Offset + 8, dataBody = data.Offset + 8;
  Wave w;
  const uint8_t encoding = U8(cwav, body);
  w.Loop = U8(cwav, body + 1) != 0;
  w.Rate = U32(cwav, body + 4);
  w.LoopStart = U32(cwav, body + 8);
  w.LoopEnd = U32(cwav, body + 12);
  if (!w.Rate || w.Rate > 192000 || !w.LoopEnd || w.LoopEnd > 48000 * 120)
    Fail("Implausible CWAV");
  if (w.LoopStart >= w.LoopEnd)
    w.Loop = false;
  const uint64_t table = body + 20;
  const auto channels = U32(cwav, table);
  if (!channels || channels > 8)
    Fail("Implausible CWAV channel count");
  w.Samples.assign(w.LoopEnd, 0.0f);
  const float weight = 1.0f / float(channels);
  for (uint32_t ch = 0; ch < channels; ++ch) {
    const auto chInfo = Ref(cwav, table + 4 + ch * 8ULL, table, 0x7100);
    if (!chInfo)
      Fail("CWAV channel missing");
    const auto samples = Ref(cwav, *chInfo, dataBody, 0x1F00);
    if (!samples)
      Fail("CWAV samples missing");
    if (encoding == 2) {
      const auto adpcm = Ref(cwav, *chInfo + 8, *chInfo, 0x0300);
      if (!adpcm)
        Fail("CWAV ADPCM info missing");
      std::array<int16_t, 16> coefs{};
      for (int i = 0; i < 16; ++i)
        coefs[i] = S16(cwav, *adpcm + i * 2ULL);
      Need(cwav, *samples, (uint64_t(w.LoopEnd) + 13) / 14 * 8);
      DecodeDspAdpcm(cwav, *samples, w.LoopEnd, coefs, w.Samples, weight);
    } else if (encoding == 1) {
      Need(cwav, *samples, uint64_t(w.LoopEnd) * 2);
      for (uint32_t i = 0; i < w.LoopEnd; ++i)
        w.Samples[i] += float(S16(cwav, *samples + i * 2ULL)) / 32768.0f * weight;
    } else if (encoding == 0) {
      Need(cwav, *samples, w.LoopEnd);
      for (uint32_t i = 0; i < w.LoopEnd; ++i)
        w.Samples[i] += float(int8_t(U8(cwav, *samples + i))) / 128.0f * weight;
    } else {
      Fail("Unsupported CWAV encoding");
    }
  }
  return w;
}

class SoundArchive {
public:
  SoundArchive(RomFsImage &image, uint64_t at, uint64_t length)
      : mImage(image), mAt(at), mLength(length) {
    const auto header = Read(0, std::min<uint64_t>(length, 0x40));
    if (U32(header, 0) != Magic("CSAR"))
      Fail("Not a CSAR");
    const auto info = FindSection(header, 0x2001, length);
    const auto file = FindSection(header, 0x2002, length);
    if (!info.Found || !file.Found)
      Fail("CSAR sections missing");
    mInfo = Read(info.Offset, info.Size);
    if (U32(mInfo, 0) != Magic("INFO"))
      Fail("CSAR INFO missing");
    mFileBody = file.Offset + 8;
    mFileBodySize = file.Size - 8;
    for (uint32_t i = 0; i < 8; ++i) {
      uint16_t type = 0;
      if (const auto table = Ref(mInfo, 8 + i * 8ULL, 8, 0, &type))
        mTables.emplace_back(type, *table);
    }
  }

  // Entry `index` of the INFO table `tableType` whose element type is `elementType`.
  std::optional<uint64_t> Entry(uint16_t tableType, uint32_t index, uint16_t elementType) const {
    for (const auto &[type, table] : mTables) {
      if (type != tableType)
        continue;
      if (index >= U32(mInfo, table))
        return std::nullopt;
      return Ref(mInfo, table + 4 + index * 8ULL, table, elementType);
    }
    return std::nullopt;
  }
  const Bytes &Info() const { return mInfo; }

  // Extent of file `id` inside the FILE block, relative to the archive.
  std::pair<uint64_t, uint64_t> FileExtent(uint32_t id) const {
    const auto entry = Entry(0x2106, id, 0x220A);
    if (!entry)
      Fail("CSAR file info missing");
    const auto location = Ref(mInfo, *entry, *entry, 0x220C);
    if (!location)
      Fail("CSAR file is not internal");
    const auto offset = S32(mInfo, *location + 4);
    const auto size = U32(mInfo, *location + 8);
    if (offset < 0 || uint64_t(offset) > mFileBodySize || size > mFileBodySize - offset)
      Fail("CSAR file outside FILE block");
    return {mFileBody + offset, size};
  }
  Bytes File(uint32_t id) {
    const auto [at, size] = FileExtent(id);
    return Read(at, size);
  }
  Bytes Read(uint64_t at, uint64_t count) {
    if (at > mLength || count > mLength - at)
      Fail("Read outside CSAR");
    return mImage.Read(mAt + at, count);
  }

  // Wave `index` of wave archive item `warItemId`, decoded and cached.
  const Wave &GetWave(uint32_t warItemId, uint32_t index) {
    const auto key = std::make_pair(warItemId, index);
    for (const auto &[k, w] : mWaves)
      if (k == key)
        return w;
    if ((warItemId >> 24) != 0x05)
      Fail("Not a wave archive id");
    const auto war = Entry(0x2103, warItemId & 0xFFFFFF, 0x2207);
    if (!war)
      Fail("Wave archive info missing");
    const auto [at, size] = FileExtent(U32(mInfo, *war));
    const auto header = Read(at, std::min<uint64_t>(size, 0x40));
    if (U32(header, 0) != Magic("CWAR"))
      Fail("Not a CWAR");
    const auto info = FindSection(header, 0x6800, size);
    const auto data = FindSection(header, 0x6801, size);
    if (!info.Found || !data.Found)
      Fail("CWAR sections missing");
    const auto infoBlock = Read(at + info.Offset, info.Size);
    const auto count = U32(infoBlock, 8);
    if (index >= count)
      Fail("Wave index outside CWAR");
    const uint64_t entry = 12 + index * 12ULL;
    if (U16(infoBlock, entry) != 0x1F00)
      Fail("CWAR wave reference invalid");
    const auto offset = S32(infoBlock, entry + 4);
    const auto length = U32(infoBlock, entry + 8);
    const uint64_t dataBodySize = data.Size - 8;
    if (offset < 0 || uint64_t(offset) > dataBodySize || length > dataBodySize - offset)
      Fail("CWAV outside CWAR");
    mWaves.emplace_back(key, DecodeCwav(Read(at + data.Offset + 8 + offset, length)));
    return mWaves.back().second;
  }

private:
  RomFsImage &mImage;
  uint64_t mAt, mLength;
  Bytes mInfo;
  uint64_t mFileBody = 0, mFileBodySize = 0;
  std::vector<std::pair<uint16_t, uint64_t>> mTables;
  std::vector<std::pair<std::pair<uint32_t, uint32_t>, Wave>> mWaves;
};

// ---------------------------------------------------------------------------------------------
class Bank {
public:
  explicit Bank(Bytes file) : mFile(std::move(file)) {
    if (U32(mFile, 0) != Magic("CBNK"))
      Fail("Not a CBNK");
    const auto info = FindSection(mFile, 0x5800);
    if (!info.Found)
      Fail("CBNK INFO missing");
    const uint64_t body = info.Offset + 8;
    const auto waves = Ref(mFile, body, body, 0x0100);
    const auto instruments = Ref(mFile, body + 8, body, 0x0101);
    if (!waves || !instruments)
      Fail("CBNK tables missing");
    const auto waveCount = std::min<uint32_t>(U32(mFile, *waves), 4096);
    for (uint32_t i = 0; i < waveCount; ++i)
      mWaveIds.emplace_back(U32(mFile, *waves + 4 + i * 8ULL), U32(mFile, *waves + 8 + i * 8ULL));
    mInstruments = *instruments;
  }
  const std::pair<uint32_t, uint32_t> &WaveId(uint32_t index) const {
    if (index >= mWaveIds.size())
      Fail("Bank wave index outside table");
    return mWaveIds[index];
  }
  std::optional<Region> Find(uint32_t program, int key, int velocity) const {
    if (program >= U32(mFile, mInstruments))
      return std::nullopt;
    const auto instrument = Ref(mFile, mInstruments + 4 + program * 8ULL, mInstruments, 0x5900);
    if (!instrument)
      return std::nullopt;
    const auto keyRegion = Chunk(*instrument, key, 0x5901);
    if (!keyRegion)
      return std::nullopt;
    const auto velocityRegion = Chunk(*keyRegion, velocity, 0x5902);
    if (!velocityRegion)
      return std::nullopt;
    return ReadRegion(*velocityRegion);
  }

private:
  // The chunk referenced at `at` (direct/range/index), resolved for `value` to a `type` region.
  std::optional<uint64_t> Chunk(uint64_t at, int value, uint16_t type) const {
    uint16_t kind = 0;
    const auto chunk = Ref(mFile, at, at, 0, &kind);
    if (!chunk)
      return std::nullopt;
    if (kind == 0x6000)
      return Ref(mFile, *chunk, *chunk, type);
    if (kind == 0x6001) {
      const auto count = U32(mFile, *chunk);
      if (count > 128)
        Fail("Bank range table too large");
      const uint64_t refs = *chunk + 4 + ((count + 3) & ~3U);
      for (uint32_t i = 0; i < count; ++i)
        if (value <= U8(mFile, *chunk + 4 + i))
          return Ref(mFile, refs + i * 8ULL, *chunk, type);
      return std::nullopt;
    }
    if (kind == 0x6002) {
      const int min = U8(mFile, *chunk), max = U8(mFile, *chunk + 1);
      if (value < min || value > max)
        return std::nullopt;
      return Ref(mFile, *chunk + 4 + uint64_t(value - min) * 8, *chunk, type);
    }
    return std::nullopt;
  }
  Region ReadRegion(uint64_t at) const {
    Region r;
    r.WaveIndex = U32(mFile, at);
    const auto flags = U32(mFile, at + 4);
    uint64_t p = at + 8;
    for (int bit = 0; bit < 32; ++bit) {
      if (!(flags & (1U << bit)))
        continue;
      const auto value = U32(mFile, p);
      switch (bit) {
      case 0:
        r.OriginalKey = int(value & 0x7F);
        break;
      case 1:
        r.Volume = int(value & 0xFF);
        break;
      case 2:
        r.Pan = int(value & 0x7F);
        break;
      case 3:
        r.Pitch = F32(mFile, p);
        if (!(r.Pitch > 0.01f && r.Pitch < 100.0f))
          r.Pitch = 1.0f;
        break;
      case 9:
        if (const auto curve = Ref(mFile, Rel(at, int32_t(value), mFile.size()),
                                   Rel(at, int32_t(value), mFile.size()))) {
          r.Envelope.Attack = U8(mFile, *curve) & 0x7F;
          r.Envelope.Decay = U8(mFile, *curve + 1) & 0x7F;
          r.Envelope.Sustain = U8(mFile, *curve + 2) & 0x7F;
          r.Envelope.Hold = U8(mFile, *curve + 3) & 0x7F;
          r.Envelope.Release = U8(mFile, *curve + 4) & 0x7F;
        }
        break;
      default:
        break;
      }
      p += 4;
    }
    return r;
  }

  Bytes mFile;
  std::vector<std::pair<uint32_t, uint32_t>> mWaveIds;
  uint64_t mInstruments = 0;
};

// ---------------------------------------------------------------------------------------------
// Sequence interpreter: produces note events, rendered afterwards.
constexpr uint32_t kOutputRate = 48000;
constexpr int kMaxTicks = 48 * 2 * 15;       // 15 s at the default tempo
constexpr double kMaxSeconds = 12.0;          // rendered length cap (notes + release tails)
constexpr size_t kMaxNotes = 512;

struct NoteEvent {
  double Start = 0, Gate = 0; // seconds
  int Key = 60, Velocity = 127;
  uint32_t Program = 0;
  int Bank = 0;               // index into the sound's bank table
  int Volume = 127, Volume2 = 127, Pan = 64;
  int MainSend = 127, FxSendA = 0;
  double Bend = 0;            // semitones
  int SweepFrom = -1;         // portamento start key, -1 none
  double SweepSeconds = 0;
  int Attack = -1, Decay = -1, Sustain = -1, Hold = -1, Release = -1; // -1 = instrument's
};

struct Track {
  bool Active = false;
  uint64_t Pc = 0;
  int Wait = 0;
  std::array<uint64_t, 3> Calls{};
  int CallDepth = 0;
  std::array<std::pair<uint64_t, int>, 3> Loops{};
  int LoopDepth = 0;
  uint32_t Program = 0;
  int Bank = 0;      // 0xB6 bank select
  int TieNote = -1;  // the track's last note (index into the note list) while tie mode is on
  int Transpose = 0, Volume = 127, Volume2 = 127, Pan = 64, Bend = 0, BendRange = 2;
  int VelocityRange = 127;
  int MainSend = 127, FxSendA = 0;
  bool NoteWait = true, Mute = false, Porta = false, Tie = false;
  int PortaKey = 60, PortaTime = 0;
  int Attack = -1, Decay = -1, Sustain = -1, Hold = -1, Release = -1;
};

class Sequencer {
public:
  // `variables`: starting values of sequence variables by index (0-47), as a game sets them on
  // the sound before it plays.
  Sequencer(const Bytes &file, uint64_t dataBody, uint64_t start,
            const std::map<int, int32_t> &variables = {})
      : mFile(file), mBody(dataBody) {
    mTracks[0].Active = true;
    mTracks[0].Pc = Rel(mBody, int64_t(start), mFile.size());
    for (const auto &[index, value] : variables)
      if (index >= 0 && size_t(index) < mVariables.size())
        mVariables[size_t(index)] = value;
  }
  // The notes played; `firstNoteOnly` stops at the end of the tick that starts the first note.
  std::vector<NoteEvent> Run(bool firstNoteOnly = false) {
    double time = 0;
    for (int tick = 0; tick < kMaxTicks; ++tick) {
      if (firstNoteOnly && !mNotes.empty())
        break;
      mNow = time;
      bool any = false;
      for (size_t t = 0; t < mTracks.size(); ++t) {
        auto &track = mTracks[t];
        if (!track.Active)
          continue;
        any = true;
        if (track.Wait > 0 && --track.Wait > 0)
          continue;
        Step(track);
      }
      if (!any)
        break;
      time += 60.0 / (double(std::max(mTempo, 1)) * std::max(mTimebase, 1));
    }
    return std::move(mNotes);
  }

private:
  uint8_t Byte(Track &t) {
    const auto v = U8(mFile, t.Pc);
    ++t.Pc;
    return v;
  }
  int16_t S16be(Track &t) {
    const int hi = Byte(t), lo = Byte(t);
    return static_cast<int16_t>(hi << 8 | lo);
  }
  uint32_t U24be(Track &t) {
    const uint32_t a = Byte(t), b = Byte(t), c = Byte(t);
    return a << 16 | b << 8 | c;
  }
  uint32_t Vlv(Track &t) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      const auto b = Byte(t);
      v = v << 7 | (b & 0x7F);
      if (!(b & 0x80))
        return v;
    }
    Fail("Invalid sequence variable-length value");
  }
  enum class Arg { U8, S8, S16, Vlv };
  enum class Mode { Plain, Random, Variable };
  // An argument, replaced by a random value or a variable after an 0xA0/0xA1 prefix.
  int32_t ReadArg(Track &t, Arg kind, Mode mode) {
    if (mode == Mode::Random) {
      const int lo = S16be(t), hi = S16be(t);
      mRandom = mRandom * 1664525U + 1013904223U;
      return hi > lo ? lo + int32_t((mRandom >> 8) % uint32_t(hi - lo + 1)) : lo;
    }
    if (mode == Mode::Variable)
      return Variable(Byte(t));
    switch (kind) {
    case Arg::U8:
      return Byte(t);
    case Arg::S8:
      return int8_t(Byte(t));
    case Arg::S16:
      return S16be(t);
    case Arg::Vlv:
      return int32_t(Vlv(t));
    }
    return 0;
  }
  int32_t &Variable(uint8_t index) {
    if (index >= mVariables.size())
      Fail("Sequence variable outside range");
    return mVariables[index];
  }
  uint64_t Target(uint32_t offset) const { return Rel(mBody, int64_t(offset), mFile.size()); }

  void Step(Track &t) {
    for (int guard = 0; guard < 256; ++guard) {
      if (!t.Active || t.Wait > 0)
        return;
      Command(t);
    }
    t.Active = false; // runaway track
  }

  void Command(Track &t) {
    uint8_t c = Byte(t);
    Mode mode = Mode::Plain;
    bool execute = true;
    int timePrefix = 0;
    if (c == 0xA2) { // if
      execute = mCompare;
      c = Byte(t);
    }
    if (c == 0xA0 || c == 0xA1) {
      mode = c == 0xA0 ? Mode::Random : Mode::Variable;
      c = Byte(t);
    } else if (c >= 0xA3 && c <= 0xA5) { // time / time-random / time-variable
      timePrefix = c;
      c = Byte(t);
    }
    auto skipTime = [&] {
      if (timePrefix == 0xA3)
        S16be(t);
      else if (timePrefix == 0xA4) {
        S16be(t);
        S16be(t);
      } else if (timePrefix == 0xA5)
        Byte(t);
    };
    if (c < 0x80) {
      const int velocity = Byte(t);
      const int length = ReadArg(t, Arg::Vlv, mode);
      if (execute)
        Note(t, c, velocity, std::max(length, 0));
      return;
    }
    switch (c) {
    case 0x80: {
      const int v = ReadArg(t, Arg::Vlv, mode);
      if (execute)
        t.Wait = std::max(v, 0);
      return;
    }
    case 0x81: {
      const int v = ReadArg(t, Arg::Vlv, mode);
      if (execute)
        t.Program = uint32_t(std::max(v, 0));
      return;
    }
    case 0x88: {
      const int number = Byte(t);
      const auto offset = U24be(t);
      if (execute && number < int(mTracks.size()) && !mTracks[number].Active) {
        auto &track = mTracks[number];
        track = Track{};
        track.Active = true;
        track.Pc = Target(offset);
      }
      return;
    }
    case 0x89: {
      const auto offset = U24be(t);
      if (execute)
        t.Pc = Target(offset);
      return;
    }
    case 0x8A: {
      const auto offset = U24be(t);
      if (!execute)
        return;
      if (t.CallDepth >= int(t.Calls.size()))
        Fail("Sequence call stack overflow");
      t.Calls[t.CallDepth++] = t.Pc;
      t.Pc = Target(offset);
      return;
    }
    case 0xFD:
      if (execute) {
        if (!t.CallDepth)
          Fail("Sequence return without call");
        t.Pc = t.Calls[--t.CallDepth];
      }
      return;
    case 0xFC:
      if (execute && t.LoopDepth) {
        auto &loop = t.Loops[t.LoopDepth - 1];
        if (loop.second == 0 || --loop.second > 0)
          t.Pc = loop.first; // 0 = endless: bounded by the tick cap
        else
          --t.LoopDepth;
      }
      return;
    case 0xFE:
      S16be(t);
      return;
    case 0xFF:
      if (execute)
        t.Active = false;
      return;
    case 0xFB: // envelope reset
      if (execute)
        t.Attack = t.Decay = t.Sustain = t.Hold = t.Release = -1;
      return;
    case 0xF0:
      Extended(t, execute);
      return;
    default:
      break;
    }
    if (c >= 0xB0 && c <= 0xDF) {
      const bool isSigned = c == 0xC3 || c == 0xC4;
      const int v = ReadArg(t, isSigned ? Arg::S8 : Arg::U8, mode);
      skipTime();
      if (execute)
        Parameter(t, c, v);
      return;
    }
    if (c >= 0xE0 && c <= 0xE7) {
      const int v = ReadArg(t, Arg::S16, mode);
      skipTime();
      if (execute && c == 0xE1 && v > 0)
        mTempo = v;
      return;
    }
    Fail("Unknown sequence command");
  }

  void Parameter(Track &t, uint8_t c, int v) {
    switch (c) {
    case 0xB0:
      mTimebase = v > 0 ? v : 48;
      break;
    case 0xB1:
      t.Hold = v & 0x7F;
      break;
    case 0xB3:
      t.VelocityRange = v;
      break;
    case 0xB6: // bank select: the following notes play from this entry of the sound's bank table
      t.Bank = v;
      break;
    case 0xC0:
      t.Pan = v;
      break;
    case 0xC1:
      t.Volume = v;
      break;
    case 0xC3:
      t.Transpose = v;
      break;
    case 0xC4:
      t.Bend = v;
      break;
    case 0xC5:
      t.BendRange = v;
      break;
    case 0xC7:
      t.NoteWait = v != 0;
      break;
    case 0xC8: // tie: a note while the track's last note still sounds holds that note on
      t.Tie = v != 0;
      if (!t.Tie)
        t.TieNote = -1;
      break;
    case 0xC9:
      t.PortaKey = std::clamp(v + t.Transpose, 0, 127);
      t.Porta = true;
      break;
    case 0xCE:
      t.Porta = v != 0;
      break;
    case 0xCF:
      t.PortaTime = v;
      break;
    case 0xD0:
      t.Attack = v & 0x7F;
      break;
    case 0xD1:
      t.Decay = v & 0x7F;
      break;
    case 0xD2:
      t.Sustain = v & 0x7F;
      break;
    case 0xD3:
      t.Release = v & 0x7F;
      break;
    case 0xD4:
      if (t.LoopDepth >= int(t.Loops.size()))
        Fail("Sequence loop stack overflow");
      t.Loops[t.LoopDepth++] = {t.Pc, v};
      break;
    case 0xD5:
      t.Volume2 = v;
      break;
    case 0xD9: // effect send A
      t.FxSendA = std::clamp(v, 0, 127);
      break;
    case 0xDB: // main send
      t.MainSend = std::clamp(v, 0, 127);
      break;
    case 0xDD:
      t.Mute = v != 0;
      break;
    default:
      break; // filters, sends, modulation, priority: not rendered
    }
  }

  void Extended(Track &t, bool execute) {
    const uint8_t c = Byte(t);
    if (c >= 0x80 && c <= 0x95) {
      auto &var = Variable(Byte(t));
      const int32_t v = S16be(t);
      if (!execute)
        return;
      switch (c) {
      case 0x80: var = v; break;
      case 0x81: var += v; break;
      case 0x82: var -= v; break;
      case 0x83: var *= v; break;
      case 0x84: if (v) var /= v; break;
      case 0x85: var = v >= 0 ? var << std::min(v, 31) : var >> std::min(-v, 31); break;
      case 0x86:
        mRandom = mRandom * 1664525U + 1013904223U;
        var = v ? int32_t((mRandom >> 8) % uint32_t(std::abs(v) + 1)) * (v < 0 ? -1 : 1) : 0;
        break;
      case 0x87: var &= v; break;
      case 0x88: var |= v; break;
      case 0x89: var ^= v; break;
      case 0x8A: var = ~v; break;
      case 0x8B: if (v) var %= v; break;
      case 0x90: mCompare = var == v; break;
      case 0x91: mCompare = var >= v; break;
      case 0x92: mCompare = var > v; break;
      case 0x93: mCompare = var <= v; break;
      case 0x94: mCompare = var < v; break;
      case 0x95: mCompare = var != v; break;
      default: break;
      }
      return;
    }
    if (c == 0xE0) { // user procedure
      S16be(t);
      return;
    }
    Fail("Unknown extended sequence command");
  }

  void Note(Track &t, int note, int velocity, int length) {
    const int key = std::clamp(note + t.Transpose, 0, 127);
    const double tick = 60.0 / (double(std::max(mTempo, 1)) * std::max(mTimebase, 1));
    // Tie mode: a note of the same key while the track's last note still sounds extends that
    // note (no new attack). A tie to another key re-keys the voice in NW4C; it is approximated
    // here by a new note.
    if (t.Tie && t.TieNote >= 0 && size_t(t.TieNote) < mNotes.size()) {
      auto &held = mNotes[size_t(t.TieNote)];
      if (held.Key == key && held.Start + held.Gate >= mNow - tick * 0.5) {
        held.Gate = mNow + length * tick - held.Start;
        t.PortaKey = key;
        if (t.NoteWait)
          t.Wait = length;
        return;
      }
    }
    t.TieNote = -1;
    if (!t.Mute && mNotes.size() < kMaxNotes && velocity > 0) {
      NoteEvent e;
      e.Start = mNow;
      e.Gate = length * tick;
      e.Key = key;
      e.Velocity = std::clamp(velocity * std::clamp(t.VelocityRange, 0, 127) / 127, 0, 127);
      e.Program = t.Program;
      e.Bank = t.Bank;
      e.Volume = t.Volume;
      e.Volume2 = t.Volume2;
      e.Pan = t.Pan;
      e.MainSend = t.MainSend;
      e.FxSendA = t.FxSendA;
      e.Bend = t.Bend / 128.0 * t.BendRange;
      if (t.Porta && t.PortaKey != key) {
        e.SweepFrom = t.PortaKey;
        // Porta time 0 glides over the note; otherwise NW4's time^2 * distance / 32 * 5 ms.
        e.SweepSeconds = t.PortaTime == 0
                             ? e.Gate
                             : t.PortaTime * t.PortaTime * std::abs(t.PortaKey - key) / 32.0 *
                                   0.005;
      }
      e.Attack = t.Attack;
      e.Decay = t.Decay;
      e.Sustain = t.Sustain;
      e.Hold = t.Hold;
      e.Release = t.Release;
      mNotes.push_back(e);
      if (t.Tie)
        t.TieNote = int(mNotes.size()) - 1;
    }
    t.PortaKey = key;
    if (t.NoteWait)
      t.Wait = length;
  }

  const Bytes &mFile;
  uint64_t mBody;
  std::array<Track, 16> mTracks{};
  std::array<int32_t, 48> mVariables{}; // local 0-15, global 16-31, track 32-47 (shared)
  bool mCompare = false;
  uint32_t mRandom = 0x1234567;
  int mTempo = 120, mTimebase = 48;
  double mNow = 0;
  std::vector<NoteEvent> mNotes;
};

// NW4 envelope rates in 0.1 dB per millisecond.
double EnvelopeRate(int value) {
  if (value >= 127)
    return 65535.0 / 256.0;
  if (value == 126)
    return 120.0;
  if (value < 50)
    return ((value << 1) + 1) / 256.0;
  return 60.0 / (127 - value);
}
double SustainLevel(int sustain) { // 0.1 dB
  if (sustain <= 0)
    return -904.0;
  return std::max(-904.0, 400.0 * std::log10(sustain / 127.0));
}

// The note's envelope: the track's override where set, else the region's.
Adshr NoteEnvelope(const NoteEvent &e, const Region &region) {
  Adshr a;
  a.Attack = e.Attack >= 0 ? e.Attack : region.Envelope.Attack;
  a.Hold = e.Hold >= 0 ? e.Hold : region.Envelope.Hold;
  a.Decay = e.Decay >= 0 ? e.Decay : region.Envelope.Decay;
  a.Sustain = e.Sustain >= 0 ? e.Sustain : region.Envelope.Sustain;
  a.Release = e.Release >= 0 ? e.Release : region.Envelope.Release;
  return a;
}

// Mixes note `e` into `mix` (interleaved stereo at `rate`) from frame `first`, held `gateFrames`
// frames, then released. e.Start is not used. `exact`: the game's own envelope constants in place
// of the NW4C approximation. `stopAtGate`: no release; the note stops at the gate's end with a
// 2 ms ramp.
void RenderNote(const NoteEvent &e, const Region &region, const Wave &wave, float gain,
                std::vector<float> &mix, uint32_t rate, size_t first, size_t gateFrames,
                const GameEnvelopeRates *exact = nullptr, bool stopAtGate = false) {
  const auto envelope = NoteEnvelope(e, region);
  const int hold = envelope.Hold, decay = envelope.Decay;
  const int sustain = envelope.Sustain, release = envelope.Release;
  const double msPerSample = 1000.0 / rate;
  double holdMs = (hold + 1) * (hold + 1) / 4.0;
  double sustainLevel = SustainLevel(sustain);
  double decayRate = EnvelopeRate(decay) * msPerSample;
  double releaseRate = EnvelopeRate(release) * msPerSample;
  double floor = -904.0, attackDone = -1.0;
  bool instantAttack = envelope.Attack >= 127;
  // Attack: 127 is instant; lower values approach 0 dB geometrically (approximation).
  double attackFactor =
      instantAttack ? 0.0
                    : std::pow(1.0 - 1.0 / (1.0 + 0.2 * (127 - envelope.Attack)), msPerSample);
  if (exact) {
    holdMs = exact->HoldMs;
    sustainLevel = exact->SustainLevel;
    decayRate = exact->DecayPerMs * msPerSample;
    releaseRate = exact->ReleasePerMs * msPerSample;
    floor = exact->FloorLevel;
    attackDone = -0.03125; // the game's attack ends above this level
    instantAttack = !(exact->AttackMultiplier > 0.0);
    attackFactor = instantAttack ? 0.0 : std::pow(exact->AttackMultiplier, msPerSample);
  }
  const size_t rampFrames = std::max<size_t>(1, rate / 500);

  const double pan = std::clamp(((e.Pan - 64) + (region.Pan - 64)) / 63.0, -1.0, 1.0);
  const float left = float(std::min(1.0, std::sqrt((1.0 - pan) / 2.0) * std::sqrt(2.0)));
  const float right = float(std::min(1.0, std::sqrt((1.0 + pan) / 2.0) * std::sqrt(2.0)));

  const double baseStep = double(wave.Rate) / rate * region.Pitch;
  const auto gateEnd = first + gateFrames;
  const auto sweepEnd = first + size_t(e.SweepSeconds * rate);
  const size_t frames = mix.size() / 2;
  const double count = double(wave.Samples.size());
  double position = 0, env = instantAttack ? 0.0 : floor;
  enum { Attack, Hold, Decay, Sustain, Release } phase = instantAttack ? Hold : Attack;
  double held = 0;
  for (size_t n = first; n < frames; ++n) {
    if (stopAtGate && n >= gateEnd + rampFrames)
      return;
    if (!stopAtGate && n >= gateEnd && phase != Release)
      phase = Release;
    switch (phase) {
    case Attack:
      env *= attackFactor;
      if (env > attackDone) {
        env = 0;
        phase = Hold;
      }
      break;
    case Hold:
      held += msPerSample;
      if (held >= holdMs)
        phase = Decay;
      break;
    case Decay:
      env -= decayRate;
      if (env <= sustainLevel) {
        env = sustainLevel;
        phase = Sustain;
      }
      break;
    case Sustain:
      break;
    case Release:
      env -= releaseRate;
      break;
    }
    if (env <= floor && phase == Release)
      return;
    double semitones = e.Key - region.OriginalKey + e.Bend;
    if (e.SweepFrom >= 0 && n < sweepEnd)
      semitones += (e.SweepFrom - e.Key) * (1.0 - double(n - first) / double(sweepEnd - first));
    const double step = baseStep * std::exp2(semitones / 12.0);
    if (wave.Loop) {
      const double loopLength = double(wave.LoopEnd - wave.LoopStart);
      while (position >= double(wave.LoopEnd))
        position -= loopLength;
    } else if (position >= count - 1) {
      return;
    }
    const auto i = size_t(position);
    const double fraction = position - double(i);
    size_t next = i + 1;
    if (next >= wave.Samples.size())
      next = wave.Loop ? wave.LoopStart : i;
    const float s = float(wave.Samples[i] * (1.0 - fraction) + wave.Samples[next] * fraction);
    float amplitude = s * gain * float(std::pow(10.0, env / 200.0));
    if (stopAtGate && n >= gateEnd)
      amplitude *= 1.0f - float(n - gateEnd + 1) / float(rampFrames);
    mix[n * 2] += amplitude * left;
    mix[n * 2 + 1] += amplitude * right;
    position += step;
  }
}

// A sequence sound's parts: its banks (by bank table index), its sequence data and start.
struct SequenceSound {
  int Volume = 127;
  std::vector<std::optional<Bank>> Banks;
  Bytes Sequence;
  uint64_t DataBody = 0;
  uint32_t Start = 0;

  std::vector<NoteEvent> Run(const std::map<int, int32_t> &variables = {},
                             bool firstNoteOnly = false) const {
    return Sequencer(Sequence, DataBody, Start, variables).Run(firstNoteOnly);
  }
  // The bank a note plays from: program numbers above 0xFFFF select one of the sound's (up to
  // four) banks, else the track's 0xB6 bank select. Null when that bank is missing.
  const Bank *BankOf(const NoteEvent &n) const {
    if (Banks.empty())
      return nullptr;
    const size_t wanted = (n.Program >> 16) != 0 ? size_t(n.Program >> 16) : size_t(std::max(n.Bank, 0));
    const auto index = std::min(wanted, Banks.size() - 1);
    return Banks[index] ? &*Banks[index] : nullptr;
  }
};

SequenceSound LoadSequenceSound(SoundArchive &archive, uint64_t sound) {
  const auto &info = archive.Info();
  SequenceSound s;
  const auto fileId = U32(info, sound);
  s.Volume = U8(info, sound + 8);
  const auto detail = Ref(info, sound + 12, sound, 0x2203);
  if (!detail)
    Fail("Not a sequence sound");
  const auto bankTable = Ref(info, *detail, *detail, 0x0100);
  const auto options = U32(info, *detail + 12);
  s.Start = options & 1 ? U32(info, *detail + 16) : 0;
  if (!bankTable)
    Fail("Sequence bank table missing");
  const auto bankCount = std::min<uint32_t>(U32(info, *bankTable), 4);
  for (uint32_t i = 0; i < bankCount; ++i) {
    const auto id = U32(info, *bankTable + 4 + i * 4ULL);
    std::optional<Bank> bank;
    if ((id >> 24) == 0x03) {
      if (const auto entry = archive.Entry(0x2101, id & 0xFFFFFF, 0x2206))
        bank.emplace(archive.File(U32(info, *entry)));
    }
    s.Banks.push_back(std::move(bank));
  }

  s.Sequence = archive.File(fileId);
  if (U32(s.Sequence, 0) != Magic("CSEQ"))
    Fail("Not a CSEQ");
  const auto data = FindSection(s.Sequence, 0x5000);
  if (!data.Found)
    Fail("CSEQ DATA missing");
  s.DataBody = data.Offset + 8;
  return s;
}

float Square127(int v) {
  const float x = float(std::clamp(v, 0, 127) / 127.0);
  return x * x;
}

GameSound RenderSequenceSound(SoundArchive &archive, uint64_t sound) {
  const auto source = LoadSequenceSound(archive, sound);
  const auto notes = source.Run();
  if (notes.empty())
    Fail("Sequence plays no notes");

  double end = 0;
  for (const auto &n : notes)
    end = std::max(end, n.Start + n.Gate);
  const double seconds = std::min(kMaxSeconds, end + 3.0); // release tails, trimmed below
  std::vector<float> mix(size_t(seconds * kOutputRate) * 2, 0.0f);
  for (const auto &n : notes) {
    const auto *bank = source.BankOf(n);
    if (!bank)
      continue;
    const auto region = bank->Find(n.Program & 0xFFFF, n.Key, n.Velocity);
    if (!region)
      continue;
    const auto [war, index] = bank->WaveId(region->WaveIndex);
    const auto &wave = archive.GetWave(war, index);
    const float gain = Square127(n.Velocity) * Square127(n.Volume) * Square127(n.Volume2) *
                       Square127(region->Volume) * float(std::clamp(source.Volume, 0, 255) / 127.0);
    RenderNote(n, *region, wave, gain, mix, kOutputRate, size_t(n.Start * kOutputRate),
               size_t(n.Gate * kOutputRate));
  }

  // Trim the silent tail (below -72 dBFS), keep a short fade-free margin.
  size_t last = 0;
  for (size_t i = 0; i < mix.size(); ++i)
    if (std::abs(mix[i]) > 0.00025f)
      last = i;
  const size_t frames = std::min(mix.size() / 2, last / 2 + 1 + kOutputRate / 100);
  if (!last)
    Fail("Sequence renders silence");
  GameSound out;
  out.SampleRate = kOutputRate;
  out.Channels = 2;
  out.Samples.resize(frames * 2);
  for (size_t i = 0; i < frames * 2; ++i)
    out.Samples[i] = int16_t(std::lround(std::clamp(mix[i], -1.0f, 1.0f) * 32767.0f));
  return out;
}

std::optional<std::pair<uint64_t, uint64_t>> FindSoundArchive(const RomFsImage &image) {
  std::optional<std::pair<uint64_t, uint64_t>> best;
  for (const auto &file : image.Files()) {
    auto name = file.Name;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    if (name.size() < 6 || !name.ends_with(".bcsar"))
      continue;
    if (!best || file.Length > best->second)
      best.emplace(file.Payload, file.Length);
  }
  return best;
}
} // namespace

std::map<uint32_t, GameSound> ReadOot3dGameSounds(const std::filesystem::path &romfs,
                                                  uint64_t offset, uint64_t size,
                                                  const std::vector<uint32_t> &soundIds) {
  std::map<uint32_t, GameSound> result;
  try {
    RomFsImage image(romfs, offset, size);
    const auto location = FindSoundArchive(image);
    if (!location)
      return result;
    SoundArchive archive(image, location->first, location->second);
    for (const auto id : soundIds) {
      if ((id >> 24) != 0x01 || result.contains(id))
        continue;
      try {
        const auto sound = archive.Entry(0x2100, id & 0xFFFFFF, 0x2200);
        if (!sound)
          continue;
        auto rendered = RenderSequenceSound(archive, *sound);
        if (!rendered.Samples.empty())
          result.emplace(id, std::move(rendered));
      } catch (...) {
        // left out
      }
    }
  } catch (...) {
    // no RomFS / archive: nothing rendered
  }
  return result;
}

std::optional<GameInstrument> ReadOot3dSoundInstrument(const std::filesystem::path &romfs,
                                                       uint64_t offset, uint64_t size,
                                                       uint32_t soundId,
                                                       const std::map<int, int32_t> &variables) {
  try {
    if ((soundId >> 24) != 0x01)
      return std::nullopt;
    RomFsImage image(romfs, offset, size);
    const auto location = FindSoundArchive(image);
    if (!location)
      return std::nullopt;
    SoundArchive archive(image, location->first, location->second);
    const auto sound = archive.Entry(0x2100, soundId & 0xFFFFFF, 0x2200);
    if (!sound)
      return std::nullopt;
    const auto source = LoadSequenceSound(archive, *sound);
    const auto notes = source.Run(variables, true);
    if (notes.empty())
      return std::nullopt;
    const auto &n = notes.front();
    const auto *bank = source.BankOf(n);
    if (!bank)
      return std::nullopt;
    const auto region = bank->Find(n.Program & 0xFFFF, n.Key, n.Velocity);
    if (!region)
      return std::nullopt;
    const auto [war, index] = bank->WaveId(region->WaveIndex);
    GameInstrument out;
    out.Wave = archive.GetWave(war, index);
    out.OriginalKey = region->OriginalKey;
    out.Pitch = region->Pitch;
    out.Pan = region->Pan;
    out.RegionVolume = region->Volume;
    const auto envelope = NoteEnvelope(n, *region);
    out.Attack = envelope.Attack;
    out.Decay = envelope.Decay;
    out.Sustain = envelope.Sustain;
    out.Hold = envelope.Hold;
    out.Release = envelope.Release;
    out.Key = n.Key;
    out.Velocity = n.Velocity;
    out.TrackVolume = n.Volume;
    out.TrackVolume2 = n.Volume2;
    out.SoundVolume = source.Volume;
    out.MainSend = n.MainSend;
    out.FxSendA = n.FxSendA;
    if (out.Wave.Samples.empty() || !out.Wave.Rate)
      return std::nullopt;
    return out;
  } catch (...) {
    return std::nullopt;
  }
}

void RenderOot3dInstrumentNote(const GameInstrument &instrument, int key, double seconds,
                               float gain, uint32_t rate, size_t startFrame,
                               std::vector<float> &stereo, bool stopAtEnd) {
  if (!rate || instrument.Wave.Samples.empty() || !instrument.Wave.Rate)
    return;
  NoteEvent e;
  e.Key = std::clamp(key, 0, 127);
  e.Pan = 64;
  Region region;
  region.OriginalKey = instrument.OriginalKey;
  region.Pitch = instrument.Pitch;
  region.Pan = instrument.Pan;
  region.Envelope = {instrument.Attack, instrument.Decay, instrument.Sustain, instrument.Hold,
                     instrument.Release};
  RenderNote(e, region, instrument.Wave, gain, stereo, rate, startFrame,
             size_t(std::max(seconds, 0.0) * rate),
             instrument.GameEnvelope ? &*instrument.GameEnvelope : nullptr, stopAtEnd);
}
} // namespace Oot3dNativeGame
