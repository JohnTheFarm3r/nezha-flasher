#pragma once

struct HWND__;

namespace app {
void Init(HWND__* hwnd);
void Frame();
void Shutdown();
bool Busy();  // a job is writing to the phone or downloading
bool RequestClose();  // true when the window may close, otherwise asks the user first
}  // namespace app
