#pragma once

struct HWND__;

namespace app {
void Init(HWND__* hwnd);
void Frame();
void Shutdown();
bool Busy();  // a job is writing to the phone or downloading
}  // namespace app
