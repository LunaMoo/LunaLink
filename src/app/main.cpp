// LunaLink: SDL2 + OpenGL + Dear ImGui shell. The screens live in app.cpp.
#include <SDL.h>

#include <cstdio>

#include "app.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include "platform.h"

// The three GL calls of the frame, looked up at run time (desktop GL is never linked, like imgui's own loader).
using GlViewport = void (*)(int, int, int, int);
using GlClearColor = void (*)(float, float, float, float);
using GlClear = void (*)(unsigned);
static GlViewport glViewport_;
static GlClearColor glClearColor_;
static GlClear glClear_;
static void LoadGl() {
    glViewport_ = reinterpret_cast<GlViewport>(SDL_GL_GetProcAddress("glViewport"));
    glClearColor_ = reinterpret_cast<GlClearColor>(SDL_GL_GetProcAddress("glClearColor"));
    glClear_ = reinterpret_cast<GlClear>(SDL_GL_GetProcAddress("glClear"));
}

static bool FileExists(const char* p) {
    SDL_RWops* f = SDL_RWFromFile(p, "rb");
    if (!f) return false;
    SDL_RWclose(f);
    return true;
}

// System fonts with Latin Extended (Polish letters); glyphs load on demand (ImGui 1.92+).
static void LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    const char* fonts[] = {
#if defined(_WIN32)
        "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf",
#elif defined(__ANDROID__)
        "/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf", "/system/fonts/NotoSans-Regular.ttf",
#else
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
#endif
        nullptr};
    for (int i = 0; fonts[i]; i++)
        if (FileExists(fonts[i]) && io.Fonts->AddFontFromFileTTF(fonts[i])) return;
    io.Fonts->AddFontDefaultVector();
}

static float DisplayScale(SDL_Window* w) {
    float ddpi = 0;
    if (SDL_GetDisplayDPI(SDL_GetWindowDisplayIndex(w), &ddpi, nullptr, nullptr) != 0 || ddpi <= 0) ddpi = ll::platform::Mobile() ? 320 : 96;
    float base = ll::platform::Mobile() ? 160.0f : 96.0f;
    float s = ddpi / base;
    return s < 1 ? 1 : s;
}

int main(int, char**) {
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "Portrait PortraitUpsideDown LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");  // keep talking to the watch while in the background
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
#if defined(IMGUI_IMPL_OPENGL_ES3)
    const char* glsl = "#version 300 es";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
    const char* glsl = "#version 130";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    int w = 480, h = 820;
    if (ll::platform::Mobile()) flags |= SDL_WINDOW_FULLSCREEN;
    SDL_Window* window = SDL_CreateWindow("LunaLink", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext gl = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, gl);
    SDL_GL_SetSwapInterval(1);
    LoadGl();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0;
    style.FrameRounding = 8;
    style.GrabRounding = 8;
    style.ChildRounding = 8;
    style.FramePadding = ImVec2(12, 8);
    style.ItemSpacing = ImVec2(10, 10);
    float scale = DisplayScale(window);
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    style.FontSizeBase = ll::platform::Mobile() ? 17.0f : 16.0f;
    LoadFonts();
    ImGui_ImplSDL2_InitForOpenGL(window, gl);
    ImGui_ImplOpenGL3_Init(glsl);

    ll::AppInit();
    bool running = true;
    while (running) {
        SDL_Event e;
        // idle: wake for input, and a few times a second for watch updates
        if (SDL_WaitEventTimeout(&e, ll::AppBusy() ? 33 : 250)) {
            do {
                ImGui_ImplSDL2_ProcessEvent(&e);
                if (e.type == SDL_QUIT) running = false;
                if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_AC_BACK && !ll::AppBack()) {
#if defined(__ANDROID__)
                    SDL_MinimizeWindow(window);  // back on the main screen: leave, keep the link
#endif
                }
            } while (SDL_PollEvent(&e));
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        ll::AppFrame();
        ImGui::Render();
#if defined(__ANDROID__)
        {  // the on-screen keyboard follows the text fields
            static bool keyboard = false;
            if (io.WantTextInput != keyboard) {
                keyboard = io.WantTextInput;
                keyboard ? SDL_StartTextInput() : SDL_StopTextInput();
            }
        }
#endif
        glViewport_(0, 0, int(io.DisplaySize.x * io.DisplayFramebufferScale.x), int(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        glClearColor_(0.07f, 0.08f, 0.10f, 1);
        glClear_(0x00004000);  // GL_COLOR_BUFFER_BIT
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
    }
    ll::AppShutdown();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
