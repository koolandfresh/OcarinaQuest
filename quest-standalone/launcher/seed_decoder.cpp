#include <jni.h>
#include <zstd.h>
#include <cstdint>

namespace {
jlong fail(JNIEnv* env, const char* message) {
    env->ThrowNew(env->FindClass("java/io/IOException"), message);
    return 0;
}
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_triaevum_android_ShaderStream_create(JNIEnv* env, jclass) {
    auto* ctx = ZSTD_createDCtx();
    // The level-19 frames use an 8 MiB window. Bound allocations on malformed input.
    if (!ctx || ZSTD_isError(ZSTD_DCtx_setParameter(ctx, ZSTD_d_windowLogMax, 24))) {
        ZSTD_freeDCtx(ctx);
        return fail(env, "Cannot initialise the shader decoder");
    }
    return reinterpret_cast<jlong>(ctx);
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_triaevum_android_ShaderStream_decode(JNIEnv* env, jclass, jlong context,
        jbyteArray source, jint pos, jint size, jbyteArray target, jint offset, jint capacity) {
    if (!context || pos < 0 || size < 0 || size > env->GetArrayLength(source) - pos ||
        offset < 0 || capacity < 1 || capacity > env->GetArrayLength(target) - offset)
        return fail(env, "Invalid shader buffer");
    auto* src = env->GetByteArrayElements(source, nullptr);
    if (!src) return 0;
    auto* dst = env->GetByteArrayElements(target, nullptr);
    if (!dst) {
        env->ReleaseByteArrayElements(source, src, JNI_ABORT);
        return 0;
    }
    ZSTD_inBuffer input{src + pos, static_cast<size_t>(size), 0};
    ZSTD_outBuffer output{dst + offset, static_cast<size_t>(capacity), 0};
    const auto status = ZSTD_decompressStream(reinterpret_cast<ZSTD_DCtx*>(context), &output, &input);
    env->ReleaseByteArrayElements(target, dst, 0);
    env->ReleaseByteArrayElements(source, src, JNI_ABORT);
    if (ZSTD_isError(status)) return fail(env, ZSTD_getErrorName(status));
    // Sign bit marks frame end. The other fields contain consumed and produced bytes.
    return static_cast<jlong>((uint64_t(status == 0) << 63) | (uint64_t(input.pos) << 32) | output.pos);
}

extern "C" JNIEXPORT void JNICALL
Java_org_triaevum_android_ShaderStream_destroy(JNIEnv*, jclass, jlong context) {
    ZSTD_freeDCtx(reinterpret_cast<ZSTD_DCtx*>(context));
}
