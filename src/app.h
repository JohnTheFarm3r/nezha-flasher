#pragma once
#include <string>

struct HWND__;

namespace app {
void Init(HWND__* hwnd);
void Frame();
void Shutdown();
bool Busy();  // a job is writing to the phone or downloading
bool RequestClose();  // true when the window may close, otherwise asks the user first
#ifdef __ANDROID__
bool Back();  // Android's back gesture. False when there is nothing to go back to in the app.
// The job shown in the notification. True while it runs.
bool Status(std::string& title, std::string& step, float& progress);
void Resumed();    // the app is back in front
bool Animating();  // the page moves by itself and needs steady frames
#endif
}  // namespace app
