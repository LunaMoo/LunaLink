#pragma once

namespace ll {
void AppInit();
void AppFrame();     // draws one frame of the UI
bool AppBusy();      // something is moving: redraw often
bool AppBack();      // Android back: true when the app used it (closed a dialog, left a tab)
void AppShutdown();
}  // namespace ll
