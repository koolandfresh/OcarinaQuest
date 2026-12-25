// Reversible SPIR-V filter for the PC installer and the Quest app. No shader is
// recompiled, optimised or dropped. All unrecognised bytes pass through as-is.
#include <cstdint>
#include <cstring>
#include <vector>
#include <unordered_map>
#include <stdexcept>
#include <algorithm>
#include <zstd.h>

#ifdef _WIN32
#define OQ_API extern "C" __declspec(dllexport)
#else
#define OQ_API extern "C" __attribute__((visibility("default")))
#endif

namespace {
using U = uint32_t;
using Byte = unsigned char;
using Bytes = std::vector<Byte>;
constexpr U magic = 0x07230203, maxColumns = 65536;

U word(const Byte* p) {
    U v;
    std::memcpy(&v, p, 4);
    return v;
}
void append(Bytes& out, U v) {
    auto p = reinterpret_cast<const Byte*>(&v);
    out.insert(out.end(), p, p+4);
}
struct Cursor {
    const Byte* p;
    size_t n;
    const Byte* take(size_t count) {
        if (count > n) throw std::runtime_error("truncated stream");
        auto start = p;
        p += count;
        n -= count;
        return start;
    }
    U read() { return word(take(4)); }
};
struct Writer {
    Byte* p;
    size_t n;
    void copy(const Byte* src, size_t count) {
        if (count > n) throw std::runtime_error("short buffer");
        if (count) std::memcpy(p, src, count);
        p += count;
        n -= count;
    }
    void write(U v) { copy(reinterpret_cast<const Byte*>(&v), 4); }
};
struct OutputColumn {
    Bytes data;
    U last = 0;
    void put(U value) {
        U d = value - last;
        last = value;
        U v = (d << 1) ^ (0u - (d >> 31));
        while (v >= 128) {
            data.push_back(Byte(v | 128));
            v >>= 7;
        }
        data.push_back(Byte(v));
    }
};
struct InputColumn {
    Cursor data;
    U last = 0;
    U get() {
        U v = 0;
        for (int shift=0; shift<=28; shift+=7) {
            U b = *data.take(1);
            v |= (b & 127) << shift;
            if (b < 128) {
                last += (v >> 1) ^ (0u - (v & 1));
                return last;
            }
        }
        throw std::runtime_error("invalid delta");
    }
};

// A shader may be unaligned in a stored ZIP. Its five-word header goes
// in the literal stream. Stop at the last complete OpFunctionEnd.
size_t moduleSize(const Byte* p, size_t remaining) {
    if (remaining < 24 || word(p) != magic || word(p+4) < 0x10000 ||
        word(p+4) > 0x10600 || word(p+16) != 0) return 0;
    size_t pos = 20, end = 0;
    while (pos+4 <= remaining) {
        U op = word(p+pos), width = op >> 16;
        if (!width || width > 4096 || width*4 > remaining-pos) break;
        if (end == pos && (op & 65535) != 54) break;
        pos += width*4;
        if (op == 0x10038) end = pos;
    }
    return end;
}

// Three streams describe runs, raw bytes and instruction headers. For
// each new (opcode, width) allocate consecutive columns for its operands.
// The decoder encounters the same instructions in the same order.
struct Layout {
    std::unordered_map<U,U> first;
    U count = 3;
    U column(U op) {
        auto [it, fresh] = first.emplace(op, count);
        if (fresh) {
            if (!(op >> 16)) throw std::runtime_error("empty instruction");
            count += (op >> 16)-1;
            if (count > maxColumns) throw std::runtime_error("too many columns");
        }
        return it->second;
    }
};

size_t filter(const Byte* src, size_t n, Writer out) {
    Layout layout;
    std::vector<OutputColumn> cols(3);
    size_t literal = 0;
    for (size_t i=0; i+24 <= n;) {
        size_t bytes = src[i] == 3 ? moduleSize(src+i, n-i) : 0;
        if (!bytes) { ++i; continue; }
        size_t end = i+bytes;
        i += 20;
        append(cols[0].data, U(i-literal));
        append(cols[0].data, U(end-i));
        cols[1].data.insert(cols[1].data.end(), src+literal, src+i);
        while (i < end) {
            U op = word(src+i);
            append(cols[2].data, op);
            U col = layout.column(op);
            if (cols.size() < layout.count) cols.resize(layout.count);
            for (U j=1; j<(op >> 16); ++j) cols[col++].put(word(src+i+4*j));
            i += 4*(op >> 16);
        }
        literal = end;
    }
    cols[1].data.insert(cols[1].data.end(), src+literal, src+n);
    auto start = out.p;
    out.write(layout.count);
    for (const auto& col: cols) {
        out.write(U(col.data.size()));
        out.copy(col.data.data(), col.data.size());
    }
    return out.p-start;
}

void restore(Cursor input, Writer out) {
    U count = input.read();
    if (count < 3 || count > maxColumns) throw std::runtime_error("bad layout");
    std::vector<InputColumn> cols;
    for (U i=0; i<count; ++i) {
        U size = input.read();
        cols.push_back({{input.take(size),size}});
    }
    Layout layout;
    auto& runs = cols[0].data;
    auto& raw = cols[1].data;
    while (runs.n) {
        U gap = runs.read(), bytes = runs.read();
        out.copy(raw.take(gap), gap);
        while (bytes) {
            U op = cols[2].data.read();
            U col = layout.column(op);
            U size = (op >> 16)*4;
            if (size > bytes || layout.count > count) throw std::runtime_error("bad instruction");
            bytes -= size;
            out.write(op);
            for (U j=1; j<(op >> 16); ++j) out.write(cols[col++].get());
        }
    }
    out.copy(raw.p, raw.n);
    if (out.n || input.n || layout.count != count) throw std::runtime_error("size mismatch");
    for (U i=2; i<count; ++i)
        if (cols[i].data.n) throw std::runtime_error("unused operands");
}
}

OQ_API int oq_filter(const Byte* src, int n, Byte* dest, int capacity) {
    try { return int(filter(src, n, {dest, size_t(capacity)})); }
    catch (...) { return 0; }
}

OQ_API int oq_unpack(const Byte* src, int n, Byte* dest, int size, int filtered) {
    try {
        if (!filtered) return ZSTD_decompress(dest, size, src, n) == size_t(size);
        if (filtered < 0 || filtered > (1 << 30)) return 0;
        Bytes temp(filtered);
        if (ZSTD_decompress(temp.data(), temp.size(), src, n) != temp.size()) return 0;
        restore({temp.data(),temp.size()}, {dest,size_t(size)});
        return 1;
    } catch (...) { return 0; }
}
