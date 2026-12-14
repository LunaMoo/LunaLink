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
jclass g_media = nullptr;
jclass g_net = nullptr;
jclass g_hc = nullptr;
jclass g_storage = nullptr;
jclass g_speech = nullptr;
jclass g_where = nullptr;
jclass g_finder = nullptr;
jclass g_notify = nullptr;
jclass g_glyphix = nullptr;
std::atomic<bool> g_connected{false};
std::atomic<bool> g_ready{false};  // Init done: callbacks may run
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
    g_media = find("org/lunamoo/lunalink/Media");
    g_net = find("org/lunamoo/lunalink/Net");
    g_hc = find("org/lunamoo/lunalink/HealthConnect");
    g_storage = find("org/lunamoo/lunalink/Storage");
    g_speech = find("org/lunamoo/lunalink/Speech");
    g_where = find("org/lunamoo/lunalink/Where");
    g_finder = find("org/lunamoo/lunalink/Finder");
    g_notify = find("org/lunamoo/lunalink/Notify");
    g_glyphix = find("org/lunamoo/lunalink/GlyphixLink");
    g_ready = true;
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
void SaveFile(const std::string& name, const Bytes& data) {
    JNIEnv* env = Env();
    if (!env) return;
    jstring n = env->NewStringUTF(name.c_str());
    jbyteArray a = env->NewByteArray(jsize(data.size()));
    env->SetByteArrayRegion(a, 0, jsize(data.size()), reinterpret_cast<const jbyte*>(data.data()));
    CallVoid(g_activity, "saveFile", "(Ljava/lang/String;[B)V", n, a);
    env->DeleteLocalRef(n);
    env->DeleteLocalRef(a);
}
bool Mobile() { return true; }

static bool StaticBool(jclass cls, const char* name) {
    JNIEnv* env = Env();
    if (!env || !cls) return false;
    jmethodID m = env->GetStaticMethodID(cls, name, "()Z");
    if (!m) {
        env->ExceptionClear();
        return false;
    }
    jboolean r = env->CallStaticBooleanMethod(cls, m);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return r;
}
bool MediaSupported() { return StaticBool(g_media, "supported"); }
bool HasMediaAccess() { return StaticBool(g_media, "hasAccess"); }
std::string DataFolder() {
    JNIEnv* env = Env();
    if (!env || !g_storage) return {};
    jmethodID m = env->GetStaticMethodID(g_storage, "folder", "()Ljava/lang/String;");
    if (!m) {
        env->ExceptionClear();
        return {};
    }
    auto s = static_cast<jstring>(env->CallStaticObjectMethod(g_storage, m));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return {};
    }
    std::string r = Str(env, s);
    if (s) env->DeleteLocalRef(s);
    return r;
}
void Speak(const std::string& text, const std::string& lang) {
    JNIEnv* env = Env();
    if (!env) return;
    jstring t = env->NewStringUTF(text.c_str()), l = env->NewStringUTF(lang.c_str());
    CallVoid(g_speech, "speak", "(Ljava/lang/String;Ljava/lang/String;)V", t, l);
    env->DeleteLocalRef(t);
    env->DeleteLocalRef(l);
}
bool LocationSupported() { return g_where != nullptr; }
bool LocationGranted() { return StaticBool(g_where, "granted"); }
void AskLocation() { CallVoid(g_where, "ask", "()V"); }
bool CurrentLocation(double& lat, double& lon, std::string& place) {
    JNIEnv* env = Env();
    if (!env || !g_where) return false;
    jmethodID m = env->GetStaticMethodID(g_where, "current", "()Ljava/lang/String;");
    if (!m) {
        env->ExceptionClear();
        return false;
    }
    auto s = static_cast<jstring>(env->CallStaticObjectMethod(g_where, m));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    std::string r = Str(env, s);
    if (s) env->DeleteLocalRef(s);
    size_t a = r.find(';'), b = a == std::string::npos ? a : r.find(';', a + 1);
    if (b == std::string::npos) return false;
    try {
        lat = std::stod(r.substr(0, a));
        lon = std::stod(r.substr(a + 1, b - a - 1));
    } catch (...) {
        return false;
    }
    place = r.substr(b + 1);
    return true;
}

void RingPhone(bool on) {
    JNIEnv* env = Env();
    if (!env || !g_finder) return;
    jmethodID m = env->GetStaticMethodID(g_finder, "ring", "(Z)V");
    if (m) env->CallStaticVoidMethod(g_finder, m, static_cast<jboolean>(on));
    if (env->ExceptionCheck()) env->ExceptionClear();
}
bool PhoneRinging() { return StaticBool(g_finder, "ringing"); }
void ForwardNotifications(bool on) {
    JNIEnv* env = Env();
    if (!env || !g_notify) return;
    jmethodID m = env->GetStaticMethodID(g_notify, "setForward", "(Z)V");
    if (m) env->CallStaticVoidMethod(g_notify, m, static_cast<jboolean>(on));
    if (env->ExceptionCheck()) env->ExceptionClear();
}
bool ReplyToNotification(const std::string& key, const std::string& text) {
    JNIEnv* env = Env();
    if (!env || !g_notify) return false;
    jmethodID m = env->GetStaticMethodID(g_notify, "reply", "(Ljava/lang/String;Ljava/lang/String;)Z");
    if (!m) {
        env->ExceptionClear();
        return false;
    }
    jstring k = env->NewStringUTF(key.c_str()), t = env->NewStringUTF(text.c_str());
    bool ok = env->CallStaticBooleanMethod(g_notify, m, k, t);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        ok = false;
    }
    env->DeleteLocalRef(k);
    env->DeleteLocalRef(t);
    return ok;
}
void GlyphixOpen(const std::string& address) {
    JNIEnv* env = Env();
    if (!env) return;
    jstring a = env->NewStringUTF(address.c_str());
    CallVoid(g_glyphix, "open", "(Ljava/lang/String;)V", a);
    env->DeleteLocalRef(a);
}
void GlyphixClose() { CallVoid(g_glyphix, "close", "()V"); }
bool GlyphixWrite(const Bytes& data) {
    JNIEnv* env = Env();
    if (!env || !g_glyphix) return false;
    jmethodID m = env->GetStaticMethodID(g_glyphix, "write", "([B)Z");
    if (!m) {
        env->ExceptionClear();
        return false;
    }
    jbyteArray arr = env->NewByteArray(jsize(data.size()));
    env->SetByteArrayRegion(arr, 0, jsize(data.size()), reinterpret_cast<const jbyte*>(data.data()));
    bool ok = env->CallStaticBooleanMethod(g_glyphix, m, arr);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        ok = false;
    }
    env->DeleteLocalRef(arr);
    return ok;
}
void PickContact(int id) { CallVoid(g_activity, "pickContact", "(I)V", jint(id)); }

void HoldMedia(bool on) {
    JNIEnv* env = Env();
    if (!env || !g_speech) return;
    jmethodID m = env->GetStaticMethodID(g_speech, "hold", "(Z)V");
    if (m) env->CallStaticVoidMethod(g_speech, m, static_cast<jboolean>(on));
    if (env->ExceptionCheck()) env->ExceptionClear();
}
void PickDataFolder() { CallVoid(g_storage, "pick", "()V"); }
void SyncDataFolder() { CallVoid(g_storage, "sync", "()V"); }
void RemoveFromDataFolder(const std::string& rel) {
    JNIEnv* env = Env();
    if (!env) return;
    jstring s = env->NewStringUTF(rel.c_str());
    CallVoid(g_storage, "remove", "(Ljava/lang/String;)V", s);
    env->DeleteLocalRef(s);
}
void RescanDataFolder(const std::string& sub) {
    JNIEnv* env = Env();
    if (!env) return;
    jstring s = env->NewStringUTF(sub.c_str());
    CallVoid(g_storage, "rescan", "(Ljava/lang/String;)V", s);
    env->DeleteLocalRef(s);
}
bool HealthConnectAvailable() { return StaticBool(g_hc, "available"); }
bool HealthConnectGranted() { return StaticBool(g_hc, "granted"); }
void HealthConnectAsk() { CallVoid(g_hc, "ask", "()V"); }
void HealthConnectWrite(const std::string& dayJson) {
    JNIEnv* env = Env();
    if (!env) return;
    jstring s = env->NewStringUTF(dayJson.c_str());
    CallVoid(g_hc, "write", "(Ljava/lang/String;)V", s);
    env->DeleteLocalRef(s);
}
void EditText(int id, const std::string& title, const std::string& value, int kind, const std::string& ok,
              const std::string& cancel) {
    JNIEnv* env = Env();
    if (!env) return;
    jstring t = env->NewStringUTF(title.c_str()), v = env->NewStringUTF(value.c_str()), o = env->NewStringUTF(ok.c_str()),
            c = env->NewStringUTF(cancel.c_str());
    CallVoid(g_activity, "editText", "(ILjava/lang/String;Ljava/lang/String;ILjava/lang/String;Ljava/lang/String;)V", jint(id), t,
             v, jint(kind), o, c);
    for (jstring s : {t, v, o, c}) env->DeleteLocalRef(s);
}
void AskMediaAccess() { CallVoid(g_media, "askAccess", "()V"); }
void MediaRefresh() { CallVoid(g_media, "refresh", "()V"); }
void MediaCommand(int key, int value) { CallVoid(g_media, "command", "(II)V", jint(key), jint(value)); }


assistant::HttpResponse Http(const assistant::HttpRequest& r) {
    assistant::HttpResponse out;
    JNIEnv* env = Env();
    if (!env || !g_net) {
        out.error = "no network access";
        return out;
    }
    jmethodID m = env->GetStaticMethodID(g_net, "request", "(Ljava/lang/String;[Ljava/lang/String;[B)[B");
    if (!m) {
        env->ExceptionClear();
        out.error = "no network access";
        return out;
    }
    jclass strCls = env->FindClass("java/lang/String");
    jobjectArray hdr = env->NewObjectArray(jsize(r.headers.size() * 2), strCls, nullptr);
    for (size_t i = 0; i < r.headers.size(); i++) {
        jstring k = env->NewStringUTF(r.headers[i].first.c_str());
        jstring v = env->NewStringUTF(r.headers[i].second.c_str());
        env->SetObjectArrayElement(hdr, jsize(i * 2), k);
        env->SetObjectArrayElement(hdr, jsize(i * 2 + 1), v);
        env->DeleteLocalRef(k);
        env->DeleteLocalRef(v);
    }
    jstring url = env->NewStringUTF(r.url.c_str());
    jbyteArray body = nullptr;  // null: GET
    if (!r.get) {
        body = env->NewByteArray(jsize(r.body.size()));
        env->SetByteArrayRegion(body, 0, jsize(r.body.size()), reinterpret_cast<const jbyte*>(r.body.data()));
    }
    auto res = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_net, m, url, hdr, body));
    if (env->ExceptionCheck()) env->ExceptionClear();
    Bytes all = Arr(env, res);
    for (jobject o : {jobject(res), jobject(body), jobject(url), jobject(hdr), jobject(strCls)})
        if (o) env->DeleteLocalRef(o);
    if (all.size() < 4) {
        out.error = "no answer";
        return out;
    }
    out.status = int(GetU32BE(all.data()));
    out.body.assign(all.begin() + 4, all.end());
    if (out.status == 0) out.error.assign(out.body.begin(), out.body.end());
    return out;
}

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

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Notify_nativeOnNotification(JNIEnv* env, jclass, jstring key,
                                                                             jstring pkg, jstring app, jstring title,
                                                                             jstring text) {
    if (g_ready && g_cb.onNotification)
        g_cb.onNotification(Str(env, key), Str(env, pkg), Str(env, app), Str(env, title), Str(env, text));
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_GlyphixLink_nativeOnData(JNIEnv* env, jclass, jbyteArray data) {
    if (g_ready && g_cb.onGlyphixData) g_cb.onGlyphixData(Arr(env, data));
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_GlyphixLink_nativeOnState(JNIEnv*, jclass, jboolean up) {
    if (g_ready && g_cb.onGlyphixState) g_cb.onGlyphixState(up);
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Media_nativeOnMedia(JNIEnv* env, jclass, jint state, jint pos, jint dur,
                                                                  jstring title, jstring artist, jint vol, jint maxVol,
                                                                  jstring app) {
    Media m;
    m.state = state;
    m.positionS = pos;
    m.durationS = dur;
    m.title = Str(env, title);
    m.artist = Str(env, artist);
    m.app = Str(env, app);
    m.volume = vol;
    m.maxVolume = maxVol;
    if (g_ready && g_cb.onMedia) g_cb.onMedia(m);
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Storage_nativeOnRescanned(JNIEnv*, jclass, jint files) {
    if (g_cb.onRescanned) g_cb.onRescanned(int(files));
}
JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_Storage_nativeOnRestored(JNIEnv*, jclass, jint files) {
    if (g_ready && g_cb.onRestored) g_cb.onRestored(int(files));
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_LunaLinkActivity_nativeOnText(JNIEnv* env, jclass, jint id, jstring text) {
    if (g_ready && g_cb.onText) g_cb.onText(int(id), Str(env, text));
}

JNIEXPORT void JNICALL Java_org_lunamoo_lunalink_LunaLinkActivity_nativeOnFile(JNIEnv* env, jclass, jstring name,
                                                                              jbyteArray data) {
    if (g_cb.onFile) g_cb.onFile(Str(env, name), Arr(env, data));
}
}
#endif
