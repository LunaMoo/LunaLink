#include "texture.h"

#include <SDL.h>

namespace ll {

namespace {
using GenFn = void (*)(int, unsigned*);
using BindFn = void (*)(unsigned, unsigned);
using ParamFn = void (*)(unsigned, unsigned, int);
using ImageFn = void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
using StoreFn = void (*)(unsigned, int);
using DelFn = void (*)(int, const unsigned*);

constexpr unsigned kTex2D = 0x0DE1, kMin = 0x2801, kMag = 0x2800, kLinear = 0x2601, kWrapS = 0x2802, kWrapT = 0x2803,
                   kClamp = 0x812F, kRGBA = 0x1908, kUByte = 0x1401, kUnpack = 0x0CF5;

template <typename F>
F Get(const char* name) {
    return reinterpret_cast<F>(SDL_GL_GetProcAddress(name));
}
}  // namespace

ImTextureID MakeTexture(const uint8_t* rgba, int w, int h) {
    static auto gen = Get<GenFn>("glGenTextures");
    static auto bind = Get<BindFn>("glBindTexture");
    static auto param = Get<ParamFn>("glTexParameteri");
    static auto image = Get<ImageFn>("glTexImage2D");
    static auto store = Get<StoreFn>("glPixelStorei");
    if (!gen || !bind || !param || !image || !store || w <= 0 || h <= 0) return ImTextureID(0);
    unsigned t = 0;
    gen(1, &t);
    bind(kTex2D, t);
    param(kTex2D, kMin, kLinear);
    param(kTex2D, kMag, kLinear);
    param(kTex2D, kWrapS, kClamp);
    param(kTex2D, kWrapT, kClamp);
    store(kUnpack, 1);
    image(kTex2D, 0, int(kRGBA), w, h, 0, kRGBA, kUByte, rgba);
    return ImTextureID(t);
}

void FreeTexture(ImTextureID t) {
    static auto del = Get<DelFn>("glDeleteTextures");
    unsigned id = unsigned(t);
    if (del && id) del(1, &id);
}

}  // namespace ll
