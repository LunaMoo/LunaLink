// Android: Bluetooth LE through Java (org.lunamoo.lunalink.Ble, BluetoothGatt) and the system file picker
// (org.lunamoo.lunalink.LunaLinkActivity). Java calls back through the native methods at the bottom.
#if defined(__ANDROID__)
#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>

#include <atomic>
#include <cstdarg>

#include "platform.h"

namespace ll::platform {

namespace {
Callbacks g_cb;
jclass g_ble = nullptr;       // global refs, looked up on the SDL thread (other threads can't FindClass app classes)
jclass g_activity = nullptr;
std::atomic<bool> g_connected{false};
std::atomic<int> g_mtu{23};

JNIEnv* Env() { return static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv()); }  // attaches worker threads too

void CallVoid(jclass cls, const char* name, const char* sig, ...) {
    JNIEnv* env = Env();
    if (!env || !cls) return;
    jmethodID m = env->GetStaticMethodID(cls, name, sig);
    if (!m) {
        env->ExceptionClear();
        return;
    }
    va_list ap;
    va_start(ap, sig);
    env->CallStaticVoidMethodV(cls, m, ap);
    va_end(ap);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

std::string Str(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string r = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return r;
}

Bytes Arr(JNIEnv* env, jbyteArray a) {
    if (!a) return {};
    jsize n = env->GetArrayLength(a);
    Bytes b(static_cast<size_t>(n));
    if (n) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(b.data()));
    return b;
}

class JavaTransport : public Transport {
public:
    bool Write(const Bytes& data, bool noResponse) override {
        JNIEnv* env = Env();
        if (!env || !g_ble) return false;
        static jmethodID m = env->GetStaticMethodID(g_ble, "write", "([BZ)Z");
        if (!m) {
            env->ExceptionClear();
            return false;
        }
        jbyteArray arr = env->NewByteArray(jsize(data.size()));
        env->SetByteArrayRegion(arr, 0, jsize(data.size()), reinterpret_cast<const jbyte*>(data.data()));
        jboolean ok = env->CallStaticBooleanMethod(g_ble, m, arr, jboolean(noResponse));
        env->DeleteLocalRef(arr);  // this thread never returns to Java: local refs would pile up
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return false;
        }
        return ok;
    }
    int Mtu() const override { return g_mtu; }
    bool Connected() const override { return g_connected; }
} g_transport;
}  // namespace

void Init(const Callbacks& cb) {
    g_cb = cb;
    JNIEnv* env = Env();
    auto find = [&](const char* n) -> jclass {
        jclass c = env->FindClass(n);
        if (!c) {
            env->ExceptionClear();
            return nullptr;
        }
        jclass g = static_cast<jclass>(env->NewGlobalRef(c));
        env->DeleteLocalRef(c);
        return g;
    };
    g_ble = find("org/lunamoo/lunalink/Ble");
    g_activity = find("org/lunamoo/lunalink/LunaLinkActivity");
}

bool HasBluetooth() { return g_ble != nullptr; }
void StartScan() { CallVoid(g_ble, "startScan", "()V"); }
void StopScan() { CallVoid(g_ble, "stopScan", "()V"); }
void Connect(const std::string& address) {
    JNIEnv* env = Env();
    jstring s = env->NewStringUTF(address.c_str());
    CallVoid(g_ble, "connect", "(Ljava/lang/String;)V", s);
    env->DeleteLocalRef(s);
}
void Disconnect() { CallVoid(g_ble, "disconnect", "()V"); }
Transport& BleTransport() { return g_transport; }
void PickFile() { CallVoid(g_activity, "pickFile", "()V"); }
bool Mobile() { return true; }

std::string Language() {
    std::string s = "en";
    if (SDL_Locale* l = SDL_GetPreferredLocales()) {
        if (l[0].language) s = std::string(l[0].language).substr(0, 2);
        SDL_free(l);
    }
    return s;
}

std::string DataDir() {
    const char* p = SDL_AndroidGetInternalStoragePath();
    return std::string(p ? p : ".") + "/";
}

}  // namespace ll::platform

using namespace ll::platform;

extern "C" {
JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Ble_nativeOnDevice(JNIEnv* env, jclass, jstring addr, jstring name,
                                                                   jint rssi, jboolean bonded) {
    Device d{Str(env, addr), Str(env, name), rssi, bool(bonded)};
    if (g_cb.onDevice) g_cb.onDevice(d);
}

// state: 0 off, 1 connecting, 2 connected
JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Ble_nativeOnState(JNIEnv* env, jclass, jint state, jint mtu,
                                                                  jstring note) {
    if (mtu > 0) g_mtu = mtu;
    g_connected = state == 2;
    if (g_cb.onState)
        g_cb.onState(state == 2 ? LinkState::Connected : state == 1 ? LinkState::Connecting : LinkState::Off, Str(env, note));
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Ble_nativeOnNotify(JNIEnv* env, jclass, jint channel, jbyteArray data) {
    if (g_cb.onNotify) g_cb.onNotify(int(channel), Arr(env, data));
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Ble_nativeOnLog(JNIEnv* env, jclass, jstring text) {
    if (g_cb.onLog) g_cb.onLog(Str(env, text));
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_LunaLinkActivity_nativeOnFile(JNIEnv* env, jclass, jstring name,
                                                                              jbyteArray data) {
    if (g_cb.onFile) g_cb.onFile(Str(env, name), Arr(env, data));
}
}
#endif
