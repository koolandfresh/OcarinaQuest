// Restores a file packed by tools/ocarinaquest_installer/compress_pc.py from the app's assets.
#include <jni.h>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../../tools/ocarinaquest_installer/pack_streams.cpp"

namespace {
constexpr uint32_t kMaxPart = 1u << 30;
constexpr size_t kHeader = 44; // magic, size, filtered size, SHA-256 of the original

struct Mapping {
    void* data;
    size_t size;
    Mapping(size_t length, int protection, int flags, int file, off_t offset)
        : data(mmap(nullptr, length, protection, flags, file, offset)), size(length) {}
    ~Mapping() { if (data != MAP_FAILED) munmap(data, size); }
    explicit operator bool() const { return data != MAP_FAILED; }
};

const char* unpackFile(int file, uint64_t offset, uint64_t length, const char* target) {
    if (length <= kHeader || length > 250000000) return "Invalid packed file";
    const uint64_t start = offset & ~uint64_t(sysconf(_SC_PAGESIZE) - 1);
    Mapping input(length + (offset - start), PROT_READ, MAP_PRIVATE, file, off_t(start));
    if (!input) return "A packed file cannot be read";
    const auto* packed = static_cast<const unsigned char*>(input.data) + (offset - start);
    uint32_t size, filtered;
    std::memcpy(&size, packed + 4, 4);
    std::memcpy(&filtered, packed + 8, 4);
    if (std::memcmp(packed, "OQP1", 4) != 0 || !size || size > kMaxPart || filtered > kMaxPart)
        return "Invalid packed file";
    Mapping output(size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (!output) return "Not enough memory. Close other apps and try again";
    if (oq_unpack(packed + kHeader, int(length - kHeader), static_cast<unsigned char*>(output.data), int(size),
                  int(filtered)) != 1)
        return "A packed file cannot be restored. Close other apps and try again";
    const int out = open(target, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out < 0) return "Cannot write to the headset's storage";
    const char* problem = nullptr;
    for (size_t done = 0; done < size && !problem;) {
        const ssize_t n = write(out, static_cast<char*>(output.data) + done, std::min<size_t>(size - done, 8u << 20));
        if (n > 0) done += size_t(n);
        else problem = "The headset's storage is full";
    }
    if (!problem && fsync(out) != 0) problem = "Cannot write to the headset's storage";
    close(out);
    return problem;
}
}

extern "C" JNIEXPORT void JNICALL
Java_org_triaevum_android_Packed_unpack(JNIEnv* env, jclass, jint file, jlong offset, jlong length, jstring target) {
    const char* path = env->GetStringUTFChars(target, nullptr);
    if (!path) return;
    const char* problem = unpackFile(file, uint64_t(offset), uint64_t(length), path);
    env->ReleaseStringUTFChars(target, path);
    if (problem) env->ThrowNew(env->FindClass("java/io/IOException"), problem);
}
