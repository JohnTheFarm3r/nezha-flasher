#pragma once
#include <string>

// What the shared UI needs from Android.
namespace mobile {

// Space taken by the status bar, the navigation bar and the on-screen keyboard, in pixels.
extern float g_safeTop, g_safeBottom, g_keyboard;

void* Asset(const char* name, int& size);  // file in the APK's assets, kept in memory

bool NeedsUsbAccess();  // a phone is connected, but Android has not given the app access to it
void AskUsbAccess();

void JobStarted();  // keeps the app running in the background until the job ends
void ShareLog(const std::wstring& file);
void Quit();

}  // namespace mobile
