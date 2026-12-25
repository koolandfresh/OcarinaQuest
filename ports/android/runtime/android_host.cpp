#include "android_host.h"

#include <SDL.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <jni.h>
#include <mutex>
#include <stdexcept>

#include "fast/backends/startup_checkpoints.h"
#include "ship/Context.h"

namespace {

std::mutex installerPageMutex;
std::string installerPage;
std::atomic<bool> pauseRequested{false};

// org.triaevum.android.diagnostics.StartupDiagnostics.nativeStage(String):
// resolved once on SDL's main thread (a Java thread, so the app's class
// loader finds the class), then called from any thread SDL attaches.
jclass diagnosticsClass = nullptr;
jmethodID nativeStageMethod = nullptr;
// org.triaevum.android.Updater (the about bar's update): status(), notes() and install(), resolved with the
// diagnostics class, called from the game's thread
jclass updaterClass = nullptr;
jmethodID updaterStatusMethod = nullptr;
jmethodID updaterInstallMethod = nullptr;
jmethodID updaterNotesMethod = nullptr;

void ReportStartupStage(const char* stage) noexcept {
    if (diagnosticsClass == nullptr || nativeStageMethod == nullptr) return;
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) return;
    if (jstring text = env->NewStringUTF(stage)) {
        env->CallStaticVoidMethod(diagnosticsClass, nativeStageMethod, text);
        env->DeleteLocalRef(text);
    }
    // Diagnostics never stop the game.
    if (env->ExceptionCheck()) env->ExceptionClear();
}

void InstallStartupCheckpoints() {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) return;
    jclass local = env->FindClass("org/triaevum/android/diagnostics/StartupDiagnostics");
    if (local != nullptr) {
        nativeStageMethod = env->GetStaticMethodID(local, "nativeStage", "(Ljava/lang/String;)V");
        if (nativeStageMethod != nullptr)
            diagnosticsClass = static_cast<jclass>(env->NewGlobalRef(local));
        env->DeleteLocalRef(local);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (jclass updater = env->FindClass("org/triaevum/android/Updater")) {
        updaterStatusMethod = env->GetStaticMethodID(updater, "status", "()Ljava/lang/String;");
        updaterInstallMethod = env->GetStaticMethodID(updater, "install", "()Z");
        updaterNotesMethod = env->GetStaticMethodID(updater, "notes", "()[B");
        if (updaterStatusMethod != nullptr && updaterInstallMethod != nullptr && updaterNotesMethod != nullptr)
            updaterClass = static_cast<jclass>(env->NewGlobalRef(updater));
        env->DeleteLocalRef(updater);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (diagnosticsClass != nullptr) Fast::SetStartupCheckpointSink(ReportStartupStage);
}

} // namespace

bool RequestAndroidInstallerPage(std::string_view page, std::string* error) {
    // "restart": the VR pause panel's "Restart to apply" - the activity starts the game again once it has ended
    if (page != "saves" && page != "diagnostics" && page != "restart") {
        if (error != nullptr) *error = "unknown installer page";
        return false;
    }
    std::lock_guard lock(installerPageMutex);
    installerPage = page;
    std::fprintf(stderr, "TRIAEVUM_INSTALLER_PAGE %s requested; quitting the game\n", installerPage.c_str());
    return true;
}

extern "C" {

// org.triaevum.android.NativeHostBridge.takeInstallerPage(): the page the
// menu asked for, once, or null. Called by the activity as the game ends.
JNIEXPORT jstring JNICALL Java_org_triaevum_android_NativeHostBridge_takeInstallerPage(JNIEnv* env, jobject) {
    std::string page;
    {
        std::lock_guard lock(installerPageMutex);
        page.swap(installerPage);
    }
    return page.empty() ? nullptr : env->NewStringUTF(page.c_str());
}

// org.triaevum.android.NativeHostBridge.requestPause(): the Activity is
// leaving the foreground (UI thread).
JNIEXPORT void JNICALL Java_org_triaevum_android_NativeHostBridge_requestPause(JNIEnv*, jobject) {
    pauseRequested.store(true, std::memory_order_release);
}

// VR (gfx_vulkan_openxr.cpp): the Java VM and the game activity for the OpenXR loader and
// XR_KHR_android_create_instance, from SDL as Majora's Mask VR's Quest build does. The activity is
// a global reference, kept for the process (the runtime may use it after instance creation).
bool TriAevumAndroidJavaContext(void** vm, void** activity) {
    static std::mutex mutex;
    static JavaVM* javaVm = nullptr;
    static jobject globalActivity = nullptr;
    std::lock_guard lock(mutex);
    if (javaVm == nullptr || globalActivity == nullptr) {
        auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
        auto local = static_cast<jobject>(SDL_AndroidGetActivity());
        if (env == nullptr || local == nullptr) return false;
        if (env->GetJavaVM(&javaVm) != JNI_OK) javaVm = nullptr;
        globalActivity = env->NewGlobalRef(local);
        env->DeleteLocalRef(local);
        if (javaVm == nullptr || globalActivity == nullptr) return false;
    }
    *vm = javaVm;
    *activity = globalActivity;
    return true;
}

} // extern "C"

std::string AndroidUpdaterStatus() {
    if (updaterClass == nullptr) return "unavailable|";
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) return "unavailable|";
    std::string text = "unavailable|";
    if (auto said = static_cast<jstring>(env->CallStaticObjectMethod(updaterClass, updaterStatusMethod))) {
        if (const char* chars = env->GetStringUTFChars(said, nullptr)) {
            text = chars;
            env->ReleaseStringUTFChars(said, chars);
        }
        env->DeleteLocalRef(said);
    }
    if (env->ExceptionCheck()) env->ExceptionClear(), text = "unavailable|";
    return text;
}

std::string AndroidUpdaterNotes() {
    if (updaterClass == nullptr) return {};
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) return {};
    std::string text;
    if (auto bytes = static_cast<jbyteArray>(env->CallStaticObjectMethod(updaterClass, updaterNotesMethod))) {
        text.resize(static_cast<size_t>(env->GetArrayLength(bytes)));
        env->GetByteArrayRegion(bytes, 0, static_cast<jsize>(text.size()), reinterpret_cast<jbyte*>(text.data()));
        env->DeleteLocalRef(bytes);
    }
    if (env->ExceptionCheck()) env->ExceptionClear(), text.clear();
    return text;
}

bool AndroidUpdaterInstall() {
    if (updaterClass == nullptr) return false;
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) return false;
    const bool started = env->CallStaticBooleanMethod(updaterClass, updaterInstallMethod) == JNI_TRUE;
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return started;
}

bool TakeAndroidPauseRequest() noexcept {
    return pauseRequested.exchange(false, std::memory_order_acq_rel);
}

void InitializeAndroidGameHost() {
    InstallStartupCheckpoints();
    Fast::StartupCheckpoint("native_host_started");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    const char* root = SDL_AndroidGetExternalStoragePath();
    if (!root || !*root) {
        throw std::runtime_error("Android application data directory is unavailable");
    }
    std::filesystem::current_path(root);
    // The managed data tree's logs (UX plan WP-05C): D/logs, D = <app
    // storage>/data, established here before any argument is parsed. Android
    // does not preserve a console stream; stdout and stderr are kept there
    // too. A launch profile's --log-directory may still route the runtime log.
    const auto logs = std::filesystem::path(root) / "data" / "logs";
    std::filesystem::create_directories(logs);
    Ship::Context::SetLogDirectory(logs.string());
    // The last five sessions' stdout and stderr are kept: native-stderr.1.log the one before this, up to .5,
    // so that a relaunch after a crash does not lose the earlier log
    for (const char* name : {"native-stdout", "native-stderr"}) {
        std::error_code ignored;
        for (int index = 4; index >= 0; --index) {
            const auto from = logs / (std::string(name) + (index == 0 ? "" : "." + std::to_string(index)) + ".log");
            if (std::filesystem::exists(from, ignored))
                std::filesystem::rename(from, logs / (std::string(name) + "." + std::to_string(index + 1) + ".log"), ignored);
        }
    }
    if (!std::freopen((logs / "native-stdout.log").c_str(), "w", stdout) ||
        !std::freopen((logs / "native-stderr.log").c_str(), "w", stderr)) {
        throw std::runtime_error("Cannot open Android runtime logs");
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    SDL_Log("OcarinaQuest game data: %s", root);
}
